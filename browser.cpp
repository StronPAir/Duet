#include "controls.h"
#include <QApplication>
#include <QDir>
#include <QNetworkProxy>
#include <QSettings>
#include <QShortcut>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTimer>
#include <QWebEnginePermission>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <QWindow>
#include <iostream>
#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <xcb/xcb.h>

QString profileDir(int i) {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + (i ? "/right" : "/left");
}
static void report(const QString &s) { std::cout << s.toStdString() << std::endl; }
int browser(QApplication &app) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    auto args = app.arguments();
    int side = args.at(2).toInt();
    QUrl proxy(args.at(4));
    if (proxy.isEmpty())
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    else
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(proxy.scheme() == "http" ? QNetworkProxy::HttpProxy : QNetworkProxy::Socks5Proxy,
                          proxy.host(), proxy.port()));
    bool test = qEnvironmentVariableIsSet("DUET_TEST");
    auto parent = args.at(3).toUInt();
    if (!parent)
        return 2;
    QWebEngineProfile profile(side ? "right" : "left");
    profile.setPersistentStoragePath(profileDir(side) + "/data");
    profile.setCachePath(profileDir(side) + "/cache");
    profile.setHttpCacheMaximumSize(48 * 1024 * 1024);
    profile.setPersistentCookiesPolicy(QWebEngineProfile::ForcePersistentCookies);
    QWebEngineView view(&profile);
    auto *page = view.page();
    if (test)
        QTimer::singleShot(19000, [page] {
            page->runJavaScript("document.title+String(window.stream?.active)",
                                [](QVariant v) { std::cerr << v.toString().toStdString() << std::endl; });
        });
    page->setBackgroundColor(QColor("#151821"));
    page->settings()->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, false);
    page->settings()->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, false);
    page->settings()->setAttribute(QWebEngineSettings::WebRTCPublicInterfacesOnly, true);
    QObject::connect(page, &QWebEnginePage::permissionRequested, [](QWebEnginePermission p) {
        auto u = p.origin();
        if (u.scheme() == "https" && u.host() == "nekto.me" && u.port(443) == 443 &&
            p.permissionType() == QWebEnginePermission::PermissionType::MediaAudioCapture)
            p.grant();
        else
            p.deny();
    });
    QWebEngineScript guard;
    guard.setWorldId(QWebEngineScript::MainWorld);
    guard.setInjectionPoint(QWebEngineScript::DocumentCreation);
    guard.setRunsOnSubFrames(true);
    guard.setSourceCode(QString::fromUtf8(R"JS(
    (()=>{
      if(location.origin!=='https://nekto.me'||!navigator.mediaDevices)return;
      %2
      window.duetQuiet=%3;
      const md=navigator.mediaDevices, get=md.getUserMedia.bind(md);
      const enumerate=md.enumerateDevices.bind(md);
      Object.defineProperty(md,'enumerateDevices',{value:async()=>{
        const all=await enumerate();
        return all.filter(x=>!x.label || x.label.includes('%1 '));
      }});
      let output;
      const contexts=new Set(), elements=new Set();
      const setOutput=HTMLMediaElement.prototype.setSinkId;
      const audioOutput=AudioContext.prototype.setSinkId;
      function route(el){
        if(!output || el.sinkId===output)return;
        const fn=el instanceof AudioContext?audioOutput:setOutput;
        fn.call(el,output).catch(()=>document.title='DUET_BAD_ROUTE');
      }
      const play=HTMLMediaElement.prototype.play;
      HTMLMediaElement.prototype.play=async function(){
        if(window.duetQuiet && !this.srcObject && this.src.endsWith('/audiochat/sound/connect.mp3')
          && document.querySelector('.callScreen__cancelCallBtn,.callScreen__findBtn')) return;
        if(output && this.sinkId!==output)await setOutput.call(this,output);
        return play.call(this);
      };
      const src=Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype,'srcObject');
      Object.defineProperty(HTMLMediaElement.prototype,'srcObject',{...src,set(v){
        if(v){
          for(const ref of elements)if(!ref.deref()||ref.deref()===this)elements.delete(ref);
          elements.add(new WeakRef(this));route(this);
        }
        src.set.call(this,v);
      }});
      window.AudioContext=new Proxy(AudioContext,{construct(C,args){
        const ctx=new C(output?{...args[0],sinkId:output}:args[0]);
        for(const ref of contexts)if(!ref.deref()||ref.deref().state==='closed')contexts.delete(ref);
        contexts.add(new WeakRef(ctx));return ctx;
      }});
      Object.defineProperty(md,'getUserMedia',{value:async c=>{
        if(!c?.audio || c.video)throw new DOMException('Audio only','NotAllowedError');
        let s;
        try{
          let devices=await enumerate();
          if(!devices.some(x=>x.kind==="audioinput"&&x.label)){
            const probe=await get({audio:{autoGainControl:false,noiseSuppression:false,echoCancellation:false}});
            try{devices=await enumerate();}finally{probe.getTracks().forEach(x=>x.stop());}
          }
          const pick=(kind,name)=>devices.find(x=>x.kind===kind && x.deviceId!=='default' && x.label.includes(name))?.deviceId;
          const input=pick('audioinput','%1 Call');
          output=pick('audiooutput','%1 Playback');
          if(!input||!output)throw Error('Missing Duet devices');
          for(const refs of [contexts,elements])for(const ref of refs){
            const obj=ref.deref();if(obj)route(obj);else refs.delete(ref);
          }
          s=await get({audio:{deviceId:{exact:input},autoGainControl:false,noiseSuppression:false,echoCancellation:false}});
          if(!s.getAudioTracks()[0]?.label.includes('%1 Call'))throw Error('Incorrect capture');
          return s;
        }catch(e){
          s?.getTracks().forEach(x=>x.stop());
          document.title='DUET_BAD_ROUTE';
          throw new DOMException('Duet input unavailable '+e,'NotReadableError');
        }
      }});
    })();
    )JS")
                            .arg(side ? "Duet Right" : "Duet Left", QString::fromUtf8(chatControls),
                                 QSettings().value("quietEnd", false).toBool() ? "true" : "false"));
    page->scripts().insert(guard);
    QObject::connect(page, &QWebEnginePage::titleChanged, [test](QString t) {
        if (t == "DUET_BAD_ROUTE")
            report("route");
        if (test)
            std::cerr << "title " << t.toStdString() << std::endl;
    });
    QObject::connect(page, &QWebEnginePage::loadFinished, [](bool ok) { report(ok ? "ready" : "error"); });
    QObject::connect(page, &QWebEnginePage::renderProcessTerminated, [](auto, int) { report("error"); });
    view.setWindowFlags(Qt::FramelessWindowHint | Qt::BypassWindowManagerHint);
    view.winId();

    view.move(0, 0);
    auto *conn = app.nativeInterface<QNativeInterface::QX11Application>()->connection();
    auto embed = [&] {
        auto cookie = xcb_reparent_window_checked(conn, view.winId(), parent, 0, 0);
        if (auto *error = xcb_request_check(conn, cookie)) {
            std::cerr << "Embed error " << int(error->error_code) << " parent " << parent << " resource "
                      << error->resource_id << std::endl;
            free(error);
            return false;
        }
        if (test)
            std::cerr << "Embedded " << view.winId() << " into " << parent << std::endl;
        return true;
    };
    if (!embed())
        return 3;
    view.show();
    // Qt tracks global coordinates, but X11 positions this child relative to its pane.
    auto pinToPane = [&] {
        const uint32_t origin[] = {0, 0};
        xcb_configure_window(conn, view.winId(), XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, origin);
        xcb_flush(conn);
    };
    pinToPane();
    QTimer verify;
    QObject::connect(&verify, &QTimer::timeout, [&] {
        auto tree = xcb_query_tree_reply(conn, xcb_query_tree(conn, view.winId()), nullptr);
        if (tree && tree->parent != parent) {
            if (!embed())
                app.quit();
            xcb_map_window(conn, view.winId());
            xcb_flush(conn);
        }
        if (tree && tree->parent == parent) {
            auto geometry = xcb_get_geometry_reply(conn, xcb_get_geometry(conn, view.winId()), nullptr);
            if (geometry && (geometry->x || geometry->y))
                pinToPane();
            free(geometry);
        }
        free(tree);
    });
    // Correct placement after Qt moves the native child. Keep a slow recovery
    // check for external X11 reparenting that does not generate a Qt move.
    verify.start(15000);
    QTimer::singleShot(0, &verify, [&verify] { QMetaObject::invokeMethod(&verify, "timeout"); });
    struct Focus : QObject {
        xcb_connection_t *conn;
        QWebEngineView *view;
        QTimer placement;

        bool eventFilter(QObject *obj, QEvent *e) override {
            if (obj == view && (e->type() == QEvent::Move || e->type() == QEvent::Show))
                placement.start(0);
            if (e->type() == QEvent::MouseButtonPress) {
                xcb_set_input_focus(conn, XCB_INPUT_FOCUS_PARENT, view->winId(), XCB_CURRENT_TIME);
                xcb_flush(conn);
            }
            return false;
        }
    } focus;
    focus.placement.setSingleShot(true);
    QObject::connect(&focus.placement, &QTimer::timeout, &verify, [&verify] {
        QMetaObject::invokeMethod(&verify, "timeout");
    });
    focus.conn = conn;
    focus.view = &view;
    app.installEventFilter(&focus);
    QShortcut fullscreen(Qt::Key_F11, &view, [] { report("fullscreen"); }, Qt::ApplicationShortcut);
    QSocketNotifier commands(STDIN_FILENO, QSocketNotifier::Read);
    QTimer monitor;
    auto last = std::make_shared<QString>();
    auto waiting = std::make_shared<bool>(false);
    QObject::connect(&monitor, &QTimer::timeout, [&] {
        if (*waiting || page->isLoading())
            return;
        *waiting = true;
        page->runJavaScript("window.duetChat?.('state')", [waiting, last](QVariant result) {
            *waiting = false;
            auto next = result.toString();
            if (*last != next) {
                if (*last == "live" && (next == "ended" || next == "idle"))
                    report("ended");
                *last = next;
            }
        });
    });
    auto watchCalls = [&](bool enabled) {
        if (enabled == monitor.isActive())
            return;
        if (enabled)
            monitor.start(350);
        else {
            monitor.stop();
            last->clear();
            last = std::make_shared<QString>();
        }
    };
    QByteArray pending;
    QObject::connect(&commands, &QSocketNotifier::activated, [&] {
        char buf[1024];
        auto n = read(0, buf, sizeof buf);
        if (n <= 0) {
            app.quit();
            return;
        }
        pending.append(buf, n);
        QSize nextSize;
        while (pending.contains('\n')) {
            auto line = pending.left(pending.indexOf('\n')).split(' ');
            pending.remove(0, pending.indexOf('\n') + 1);
            if (line[0] == "size" && line.size() == 3)
                nextSize = QSize(line[1].toInt(), line[2].toInt());
            if (line[0] == "paired" && line.size() == 2)
                watchCalls(line[1] == "1");
            if (line[0] == "quiet" && line.size() == 2)
                page->runJavaScript(line[1] == "1" ? "window.duetQuiet=true" : "window.duetQuiet=false");
            if (line[0] == "start" || line[0] == "finish") {
                auto action = line[0];
                page->runJavaScript(action == "start" ? "window.duetChat?.('start')"
                                                      : "window.duetChat?.('finish')",
                                    [action](QVariant ok) {
                                        if (!ok.toBool() && action == "start")
                                            report("busy");
                                    });
            }
            if (line[0] == "quit")
                app.quit();
            if (line[0] == "reload")
                view.load(QUrl("https://nekto.me/audiochat"));
        }
        if (nextSize.isValid() && nextSize != view.size()) {
            view.resize(nextSize);
            pinToPane();
        }
    });
    if (test && !qEnvironmentVariableIsSet("DUET_LIVE"))
        view.setHtml(R"HTML(<body style="background:#222;color:white"><h1>Duet test</h1>
    <script>
    navigator.mediaDevices.getUserMedia({audio:true}).then(s=>{
      window.stream=s;document.title=s.getAudioTracks()[0].label;
      const a=new AudioContext(),o=a.createOscillator(),g=a.createGain();g.gain.value=0.02;
      o.frequency.value=document.title.includes('Left')?600:1200;
      const an=a.createAnalyser();an.fftSize=4096;a.createMediaStreamSource(s).connect(an);
      const data=new Float32Array(an.frequencyBinCount);
      setInterval(()=>{
        an.getFloatFrequencyData(data);let peak=Math.max(...data);
        if(peak>-52)document.title=s.getAudioTracks()[0].label+' received '+Math.round(data.indexOf(peak)*a.sampleRate/an.fftSize);
      },500);
      o.connect(g).connect(a.destination);o.start();window.ctx=a;
    }).catch(e=>document.title=e.toString());
    </script>)HTML",
                     QUrl("https://nekto.me/audiochat"));
    else
        view.load(QUrl("https://nekto.me/audiochat"));
    return app.exec();
}
