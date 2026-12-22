#include "audio.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

// Each destination has exactly two possible inputs, never its own signal.
struct MixPlan {
    int first, second;
    float firstGain, secondGain;
    float sample(float x, float y) const {
        return std::clamp((x * firstGain + y * secondGain) * .01f, -1.f, 1.f);
    }
};
static MixPlan plan(const Audio &a, int out) {
    auto gain = [&](int i) { return float(a.gain[i].load(std::memory_order_relaxed)); };
    if (out == 2)
        return {0, 1, a.listen[0] ? gain(3) : 0.f, a.listen[1] ? gain(4) : 0.f};
    int peer = 1 - out;
    return {peer, 2, a.cross[peer] ? gain(peer) : 0.f, a.mic && a.send[out] ? gain(2) : 0.f};
}
float Audio::mix(int d, float l, float r, float v) const {
    const float inputs[] = {l, r, v};
    auto m = plan(*this, d);
    return m.sample(inputs[m.first], inputs[m.second]);
}
int Audio::test() {
    Audio a;
    for (int bits = 0; bits < 128; bits++) {
        a.mic = bits & 1;
        for (int i = 0; i < 2; i++) {
            a.send[i] = bits & (2 << i);
            a.cross[i] = bits & (8 << i);
            a.listen[i] = bits & (32 << i);
        }
        for (int k = 0; k < 3; k++) {
            float l = k == 0, r = k == 1, v = k == 2;
            if (a.mix(0, l, r, v) != (r * a.cross[1] + v * a.mic * a.send[0]) ||
                a.mix(1, l, r, v) != (l * a.cross[0] + v * a.mic * a.send[1]) ||
                a.mix(2, l, r, v) != (l * a.listen[0] + r * a.listen[1]))
                return 1;
        }
    }
    a.gain[3] = 200;
    return a.mix(2, .3f, 0, 0) == .6f && a.mix(2, 1, 1, 1) == 1 ? 0 : 1;
}
// Each capture has two single-producer/single-consumer queues. Drop stale blocks after pauses.
struct Queue {
    static constexpr unsigned N = 16384;
    float samples[N]{};
    alignas(64) std::atomic<unsigned> head{};
    alignas(64) std::atomic<unsigned> tail{};
    std::atomic<bool> overflow{};
    void push(const float *src, unsigned n) {
        unsigned h = head.load(std::memory_order_relaxed);
        if (h - tail.load(std::memory_order_acquire) + n > N) {
            overflow = true;
            return;
        }
        unsigned pos = h % N, first = std::min(n, N - pos);
        std::memcpy(samples + pos, src, first * sizeof(float));
        if (n > first)
            std::memcpy(samples, src + first, (n - first) * sizeof(float));
        head.store(h + n, std::memory_order_release);
    }
    void discard() {
        tail.store(head.load(std::memory_order_acquire), std::memory_order_release);
    }
    void read(float *dst, unsigned n) {
        unsigned t = tail.load(std::memory_order_relaxed), h = head.load(std::memory_order_acquire);
        if (overflow.exchange(false))
            t = h;
        if (h - t > n + 2048)
            t = h - n;
        unsigned count = std::min(n, h - t);
        unsigned pos = t % N, first = std::min(count, N - pos);
        std::memcpy(dst, samples + pos, first * sizeof(float));
        if (count > first)
            std::memcpy(dst + first, samples, (count - first) * sizeof(float));
        std::fill(dst + count, dst + n, 0.f);
        tail.store(t + count, std::memory_order_release);
    }
};
struct Audio::Engine {
    Audio &a;
    pw_thread_loop *loop = pw_thread_loop_new("duet", nullptr);
    pw_context *ctx = nullptr;
    pw_core *core = nullptr;
    bool running = false;
    Queue queues[3][2];
    Queue &route(int src, int dst) { return queues[src][dst - (dst > src)]; }
    float scratch[3][8192];
    struct Port {
        Engine *e;
        int id;
        pw_stream *s;
        spa_hook hook;
    } ports[6]{};
    pw_stream_events events{};
    Engine(Audio &audio) : a(audio) {
        events.version = PW_VERSION_STREAM_EVENTS;
        events.state_changed = [](void *data, pw_stream_state, pw_stream_state state, const char *msg) {
            auto &p = *static_cast<Port *>(data);
            if (state == PW_STREAM_STATE_STREAMING && (p.id == 3 || p.id == 4))
                p.e->a.normalize[p.id - 3] = true;
            if (state != PW_STREAM_STATE_STREAMING && p.id >= 3)
                for (int src = 0; src < 3; ++src)
                    if (src != p.id - 3)
                        p.e->route(src, p.id - 3).overflow = true;
            if (state == PW_STREAM_STATE_ERROR) {
                fprintf(stderr, "Duet %d: %s\n", p.id, msg ? msg : "error");
                p.e->a.failed = true;
            }
        };
        events.process = [](void *data) {
            auto &p = *static_cast<Port *>(data);
            auto &e = *p.e;
            pw_buffer *b = pw_stream_dequeue_buffer(p.s);
            if (!b)
                return;
            auto &d = b->buffer->datas[0];
            auto *f = static_cast<float *>(d.data);
            if (f && p.id < 3) {
                unsigned off = std::min(d.chunk->offset, d.maxsize);
                unsigned n = std::min(d.chunk->size, d.maxsize - off) / 4;
                f += off / 4;
                if (e.a.metering.load(std::memory_order_relaxed)) {
                    float level = 0;
                    for (unsigned j = 0; j < n; j++)
                        level = std::max(level, std::abs(f[j]));
                    e.a.peak[p.id] = int(std::min(level, 1.f) * 1000);
                }
                for (int i = 0; i < 3; i++)
                    if (i != p.id) {
                        bool enabled = p.id == 2 ? e.a.mic && e.a.send[i]
                                       : i == 2  ? bool(e.a.listen[p.id])
                                                 : bool(e.a.cross[p.id]);
                        if (enabled)
                            e.route(p.id, i).push(f, n);
                        else
                            e.route(p.id, i).overflow = true;
                    }
            } else if (f) {
                unsigned n = std::min<unsigned>(8192, d.maxsize / 4);
                if (b->requested)
                    n = std::min<uint64_t>(n, b->requested);
                int out = p.id - 3;
                const auto m = plan(e.a, out);
                auto &first = e.route(m.first, out);
                auto &second = e.route(m.second, out);
                if (m.firstGain && m.secondGain) {
                    auto *other = e.scratch[out];
                    first.read(f, n);
                    second.read(other, n);
                    for (unsigned j = 0; j < n; ++j)
                        f[j] = m.sample(f[j], other[j]);
                } else if (m.firstGain || m.secondGain) {
                    (m.firstGain ? second : first).discard();
                    (m.firstGain ? first : second).read(f, n);
                    const float gain = m.firstGain + m.secondGain;
                    for (unsigned j = 0; j < n; ++j)
                        f[j] = std::clamp(f[j] * gain * .01f, -1.f, 1.f);
                } else {
                    first.discard();
                    second.discard();
                    std::fill_n(f, n, 0.f);
                }
                d.chunk->offset = 0;
                d.chunk->size = n * 4;
                d.chunk->stride = 4;
                b->size = n;
            }
            pw_stream_queue_buffer(p.s, b);
        };
    }
    bool open(const std::string &input, const std::string &output) {
        if (!loop)
            return false;
        ctx = pw_context_new(pw_thread_loop_get_loop(loop), nullptr, 0);
        if (!ctx || !(core = pw_context_connect(ctx, nullptr, 0)))
            return false;
        const char *names[] = {"duet.left.play", "duet.right.play", "duet.mic",
                               "duet.left.call", "duet.right.call", "duet.phones"};
        const char *desc[] = {"Duet Left Playback", "Duet Right Playback", "Duet Mic",
                              "Duet Left Call",     "Duet Right Call",     "Duet Monitor"};
        for (int i = 0; i < 6; i++) {
            auto &p = ports[i];
            p.e = this;
            p.id = i;
            bool hw = i == 2 || i == 5;
            auto *props = pw_properties_new(PW_KEY_NODE_NAME, names[i], PW_KEY_NODE_DESCRIPTION, desc[i],
                                            PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_NODE_LATENCY, "480/48000",
                                            PW_KEY_NODE_DONT_RECONNECT, "false", nullptr);
            if (!hw) {
                pw_properties_set(props, PW_KEY_MEDIA_CLASS, i < 2 ? "Audio/Sink" : "Audio/Source");
                pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
                pw_properties_set(props, PW_KEY_PRIORITY_SESSION, "1");
                pw_properties_set(props, "state.restore-props", "false");
            } else {
                auto &target = i == 2 ? input : output;
                if (!target.empty()) {
                    pw_properties_set(props, PW_KEY_TARGET_OBJECT, target.c_str());
                    pw_properties_set(props, "node.dont-fallback", "true");
                }
            }
            p.s = pw_stream_new(core, desc[i], props);
            if (!p.s)
                return false;
            pw_stream_add_listener(p.s, &p.hook, &events, &p);
            uint8_t buf[1024];
            spa_pod_builder builder = SPA_POD_BUILDER_INIT(buf, sizeof buf);
            spa_audio_info_raw info{};
            info.format = SPA_AUDIO_FORMAT_F32;
            info.rate = 48000;
            info.channels = 1;
            info.position[0] = SPA_AUDIO_CHANNEL_MONO;
            const spa_pod *format = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);
            auto flags = pw_stream_flags(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS |
                                         (hw ? PW_STREAM_FLAG_AUTOCONNECT : 0));
            if (pw_stream_connect(p.s, i < 3 ? PW_DIRECTION_INPUT : PW_DIRECTION_OUTPUT, PW_ID_ANY, flags,
                                  &format, 1) < 0)
                return false;
        }
        return running = pw_thread_loop_start(loop) == 0;
    }
    ~Engine() {
        if (running)
            pw_thread_loop_stop(loop);
        for (auto &p : ports)
            if (p.s)
                pw_stream_destroy(p.s);
        if (core)
            pw_core_disconnect(core);
        if (ctx)
            pw_context_destroy(ctx);
        if (loop)
            pw_thread_loop_destroy(loop);
    }
};
Audio::Audio() { pw_init(nullptr, nullptr); }
Audio::~Audio() { stop(); }
void Audio::stop() { engine.reset(); }
bool Audio::start(std::string input, std::string output) {
    stop();
    failed = false;
    engine = std::make_unique<Engine>(*this);
    if (engine->open(input, output))
        return true;
    engine.reset();
    return false;
}
