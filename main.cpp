#include "audio.h"
#include "design.h"
#include <QLocalServer>
#include <QLocalSocket>
#include <QtWidgets>
#include <signal.h>
#include <sys/stat.h>
int browser(QApplication &);
QString profileDir(int);

static QByteArray run(QString cmd, QStringList args) {
    QProcess p;
    p.start(cmd, args);
    if (!p.waitForFinished(1800) || p.exitCode() != 0)
        return {};
    return p.readAllStandardOutput().trimmed();
}
// Keep device discovery off the GUI's synchronous path. A closed dialog
// disconnects its callbacks while the process finishes independently.
static void queryAudio(QObject *receiver, QStringList args, std::function<void(QByteArray)> done) {
    auto p = new QProcess(qApp);
    QObject::connect(p, &QProcess::finished, receiver, [p, done](int code, QProcess::ExitStatus status) {
        done(status == QProcess::NormalExit && !code ? p->readAllStandardOutput() : QByteArray{});
    });
    QObject::connect(p, &QProcess::finished, p, &QObject::deleteLater);
    QObject::connect(p, &QProcess::errorOccurred, receiver, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done({});
    });
    QObject::connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            p->deleteLater();
    });
    QTimer::singleShot(1800, p, &QProcess::kill);
    p->start("pactl", args);
}
static QString keyPath() {
    auto fusion = QDir::homePath() + "/.config/fusion-pro/config/hypr/user.lua";
    return QFileInfo::exists(fusion) ? fusion : QDir::homePath() + "/.config/hypr/user.lua";
}
static QString bindKey(QString key) {
    QString path = keyPath();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return "Не удалось открыть " + path;
    auto data = f.readAll();
    f.close();
    QByteArray marker = "-- Duet microphone key";
    int pos = data.indexOf(marker);
    if (pos >= 0) {
        int end = data.indexOf("-- End Duet", pos);
        if (end < 0)
            return "Проверьте блок Duet в user.lua";
        data.remove(pos, end - pos + 11);
    }
    if (!key.isEmpty()) {
        const auto exe = QCoreApplication::applicationFilePath();
        QString quoted = exe;
        quoted.replace("'", "'\\''");
        QString shell = "'" + quoted + "' --mute";
        auto lua = QJsonDocument(QJsonArray{shell}).toJson(QJsonDocument::Compact);
        data += "\n" + marker + "\nhl.bind(\"" + key.toUtf8() + "\", hl.dsp.exec_cmd(" +
                lua.mid(1, lua.size() - 2) + "))\n-- End Duet\n";
    }
    auto backup = path + ".duet-" + QString::number(QDateTime::currentMSecsSinceEpoch()) + ".bak";
    if (!QFile::copy(path, backup))
        return "Не удалось создать резервную копию";
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
        return "Ошибка записи user.lua";
    run("hyprctl", {"reload", "config-only"});
    auto errors = run("hyprctl", {"configerrors"});
    if (!errors.isEmpty()) {
        QFile old(backup);
        if (!old.open(QIODevice::ReadOnly))
            return "Ошибка чтения копии";
        QSaveFile restore(path);
        if (restore.open(QIODevice::WriteOnly)) {
            restore.write(old.readAll());
            restore.commit();
        }
        run("hyprctl", {"reload", "config-only"});
        return QString::fromUtf8(errors);
    }
    return {};
}
struct Pane : QWidget {
    QProcess worker;
    int side;
    QLabel *state;
    QString proxy;
    std::function<void()> ended;
    void command(QByteArray msg) {
        if (worker.state() == QProcess::Running)
            worker.write(msg + "\n");
    }
    Pane(int i, QLabel *label) : side(i), state(label) {
        setAttribute(Qt::WA_NativeWindow);
        worker.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        connect(&worker, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker.canReadLine()) {
                auto line = worker.readLine().trimmed();
                if (line == "ended" && ended)
                    ended();
                if (line == "busy")
                    QToolTip::showText(state->mapToGlobal(QPoint(0, 22)),
                                       side ? "Справа нет доступной кнопки старта"
                                            : "Слева нет доступной кнопки старта",
                                       state);
                if (line == "fullscreen")
                    window()->isFullScreen() ? window()->showNormal() : window()->showFullScreen();
                if (line == "ready")
                    state->setText(side ? (proxy.isEmpty() ? "ПРАВЫЙ" : "П · PROXY") : "ЛЕВЫЙ");
                if (line == "error")
                    state->setText("ОШИБКА");
                if (line == "route")
                    state->setText("ВХОД!");
            }
        });
        connect(&worker, &QProcess::finished, this, [this] { state->setText("ОФЛАЙН"); });
        connect(&worker, &QProcess::started, this, [this] { fit(); });
    }
    void fit() {
        if (worker.state() == QProcess::Running)
            worker.write("size " + QByteArray::number(width()) + " " + QByteArray::number(height()) + "\n");
    }
    void resizeEvent(QResizeEvent *) override { fit(); }
    void stop() {
        if (worker.state() != QProcess::NotRunning) {
            worker.write("quit\n");
            if (!worker.waitForFinished(2200)) {
                worker.kill();
                worker.waitForFinished(1000);
            }
        }
    }
    ~Pane() { stop(); }
    void start() {
        stop();
        state->setText("•••");
        auto env = QProcessEnvironment::systemEnvironment();
        QString prefix = side ? "duet.right" : "duet.left";
        env.insert("PULSE_SOURCE", prefix + ".call");
        env.insert("PULSE_SINK", prefix + ".play");
        for (QString var : {"http_proxy", "https_proxy", "all_proxy", "no_proxy"}) {
            env.remove(var);
            env.remove(var.toUpper());
        }
        QString flags = "--autoplay-policy=no-user-gesture-required";
        if (proxy.isEmpty())
            flags += " --no-proxy-server";
        else
            flags +=
                " --proxy-server=" + proxy + " --force-webrtc-ip-handling-policy=disable_non_proxied_udp";
        env.insert("QTWEBENGINE_CHROMIUM_FLAGS", flags);
        worker.setProcessEnvironment(env);
        worker.start(QCoreApplication::applicationFilePath(),
                     {"--pane", QString::number(side), QString::number(winId()), proxy});
    }
};

static const char *style = R"CSS(
QWidget {background:#12141c;color:#ecedf6;font-family:Inter;font-size:13px;}
QLabel {background:transparent;font-weight:600;}
QPushButton,QComboBox,QLineEdit {border:1px solid #343747;border-radius:8px;padding:6px 6px;background:#222532;font-weight:600;}
QPushButton:hover {background:#333749;border-color:#646881;}
QPushButton:checked {background:#23443f;color:#78f3ce;border-color:#357b6c;}
QPushButton#mic {background:#482733;color:#ff9daa;border-color:#723648;}
QPushButton#mic:checked {background:#255545;color:#86ffcf;border-color:#357b6c;}
QPushButton#panic {color:#ffa4b6;background:#30202d;}
QPushButton#start {background:#bcaaff;color:#17132a;border:0;padding:8px 14px;font-weight:700;}
QPushButton#start:hover {background:#d3c7ff;}
QPushButton#start:disabled {background:#494557;color:#b1adc2;}
QComboBox#target {background:#2c2740;color:#d9ceff;border-color:#514670;padding:6px 10px;}
QCheckBox {spacing:10px;padding:4px;}
QCheckBox::indicator {width:17px;height:17px;border-radius:5px;border:1px solid #625779;background:#222532;}
QCheckBox::indicator:checked {background:#78f3ce;border:3px solid #397f70;}
QSlider#right::sub-page:horizontal {background:#69decb;}
QSlider::groove:horizontal {height:4px;background:#383c50;border-radius:2px;}
QSlider::sub-page:horizontal {background:#aa94ff;border-radius:2px;}
QSlider::handle:horizontal {background:#f1edff;width:12px;margin:-4px 0;border-radius:6px;}
QProgressBar {background:#292c39;border:0;border-radius:2px;}
QProgressBar::chunk {background:#60ebc3;border-radius:2px;}
QToolTip {color:white;background:#24283a;border:1px solid #56597a;}
)CSS";
static QPushButton *button(QString title, QString tip, bool toggle = false, bool on = false) {
    auto b = new QPushButton(title);
    b->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    b->setToolTip(tip);
    b->setCursor(Qt::PointingHandCursor);
    b->setCheckable(toggle);
    b->setChecked(on);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}
static void slider(QBoxLayout *row, std::atomic<int> &gain, bool right = false) {
    auto s = new QSlider(Qt::Horizontal);
    s->setRange(0, 200);
    if (right)
        s->setObjectName("right");
    s->setValue(gain);
    s->setMinimumWidth(35);
    auto value = new QLabel(QString::number(gain) + "%");
    value->setFixedWidth(40);
    value->setAlignment(Qt::AlignCenter);
    QObject::connect(s, &QSlider::valueChanged, value, [&gain, value](int v) {
        gain = v;
        value->setText(QString::number(v) + "%");
    });
    row->addWidget(s, 1);
    row->addWidget(value);
}
static QIcon logo() {
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(QColor("#191a2b"));
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(0, 0, 64, 64, 15, 15);
    int h[] = {16, 36, 26, 44, 18};
    for (int i = 0; i < 5; i++) {
        p.setBrush(QColor(i < 3 ? "#b69aff" : "#67ebce"));
        p.drawRoundedRect(9 + 10 * i, 32 - h[i] / 2, 6, h[i], 3, 3);
    }
    return QIcon(pm);
}
struct Window : QWidget {
    QSettings cfg;
    int generation = 0;
    Audio audio;
    Pane *panes[2];
    QPushButton *mic, *cross[2];
    Deck *deck;
    QSplitter *split;
    QComboBox *target;
    QProgressBar *meters[3];
    QSystemTrayIcon tray{logo()};
    QMenu menu;
    QTimer tick;
    bool started = false;
    QPushButton *launch, *finishBoth;
    void setSolo(bool on) {
        deck->solo = on;
        for (auto &b : deck->blocks)
            if (b.id == "right" || b.id == "link")
                b.box->setVisible(!on);
        panes[1]->setVisible(!on);
        target->setVisible(!on);
        audio.send[0] = on || target->currentIndex() != 2;
        audio.send[1] = !on && target->currentIndex() != 1;
        launch->setText(on ? "▶  Старт" : "▶  Старт обоих");
        launch->setToolTip(on ? "Начать поиск" : "Начать поиск в обеих панелях");
        finishBoth->setText(on ? "Завершить" : "Завершить оба");
        finishBoth->setToolTip(on ? "Завершить разговор или поиск" : "Завершить оба разговора или поиск");
        deck->setCentered(deck->centered);
        updateMic();
    }
    void silence() {
        mic->setChecked(false);
        for (auto b : cross)
            b->setChecked(false);
    }
    void toggle() {
        if (isVisible() && !isMinimized())
            hide();
        else {
            show();
            raise();
            activateWindow();
        }
    }
    void updateMic() {
        bool on = mic->isChecked();
        audio.mic = on;
        mic->setText(on ? "Микр. вкл" : "Микр. выкл");
        tray.setToolTip("Duet · " + mic->text() + " · " + (deck->solo ? QString("Один собеседник") : target->currentText()));
        setWindowTitle("Duet — " + mic->text());
    }
    QProgressBar *meter(int i) {
        auto m = meters[i] = new QProgressBar;
        m->setRange(0, 100);
        m->setTextVisible(false);
        m->setFixedSize(25, 5);
        return m;
    }
    Window() {
        setWindowIcon(logo());
        resize(1450, 850);
        for (int i = 0; i < 5; i++)
            audio.gain[i] = qBound(0, cfg.value("gain" + QString::number(i), 100).toInt(), 200);
        auto root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        deck = new Deck(cfg);
        root->addWidget(deck);
        auto bar = deck->group("run", "Запуск", 370);
        auto mark = new QLabel;
        mark->setPixmap(logo().pixmap(32, 32));
        mark->setFixedWidth(32);
        deck->branding = new QWidget;
        auto identity = new QHBoxLayout(deck->branding);
        identity->setContentsMargins(0, 0, 14, 0);
        identity->setSpacing(6);
        identity->addWidget(mark);
        auto brand = new QLabel("DUET");
        brand->setStyleSheet(" font-size:15px; font-weight:800; letter-spacing:2px;");
        identity->addWidget(brand);
        bar->addWidget(deck->branding);
        launch = button("▶  Старт обоих", "Начать поиск в обеих панелях");
        launch->setObjectName("start");
        bar->addWidget(launch);
        connect(launch, &QPushButton::clicked, this, [this] {
            if (!started)
                return;
            for (auto p : panes)
                p->command("start");
            launch->setEnabled(false);
            QTimer::singleShot(1400, launch, [this] { launch->setEnabled(true); });
        });
        finishBoth = button("Завершить оба", "Завершить разговор или остановить поиск в обеих панелях");
        finishBoth->setObjectName("finishBoth");
        bar->addWidget(finishBoth);
        connect(finishBoth, &QPushButton::clicked, this, [this] {
            if (started)
                for (auto p : panes)
                    p->command("finish");
        });
        bar = deck->group("mic", "Микрофон", 337);
        mic = button("Микр. выкл", "Включить свой голос в Duet", true);
        mic->setObjectName("mic");
        mic->setFixedWidth(100);
        bar->addWidget(mic);
        bar->addWidget(meter(2));
        connect(mic, &QPushButton::toggled, this, [this] { updateMic(); });
        target = new QComboBox;
        target->setObjectName("target");
        target->setFixedWidth(165);
        target->addItems({"Обоим", "Только левому", "Только правому"});
        target->setToolTip("Кому передавать мой голос при включённом микрофоне");
        bar->addWidget(target);
        auto choose = [this](int index) {
            audio.send[0] = false;
            audio.send[1] = false;
            audio.send[0] = index != 2;
            audio.send[1] = index != 1;
            cfg.setValue("target", index);
            updateMic();
        };
        target->setCurrentIndex(qBound(0, cfg.value("target", 0).toInt(), 2));
        choose(target->currentIndex());
        connect(target, &QComboBox::currentIndexChanged, this, choose);
        auto editRow = new QWidget;
        auto tools = new QHBoxLayout(editRow);
        tools->setContentsMargins(12, 2, 12, 6);
        tools->addWidget(new QLabel(
            "Перетащи блок на другой блок, чтобы изменить порядок. Тяни за ↔ для изменения ширины."));
        auto done = button("Готово", "Завершить редактирование");
        tools->addWidget(done);
        root->addWidget(editRow);
        editRow->hide();
        split = new QSplitter(Qt::Horizontal);
        split->setChildrenCollapsible(false);
        split->setHandleWidth(7);
        split->setStyleSheet(
            "QSplitter::handle{background:#272938} QSplitter::handle:hover{background:#a78bfa}");
        root->addWidget(split, 1);
        for (int i = 0; i < 2; i++) {
            auto label = new QLabel(i ? "ПРАВЫЙ" : "ЛЕВЫЙ");
            bar = deck->group(i ? "right" : "left", i ? "Правый канал" : "Левый канал", 322);
            label->setObjectName(i ? "right" : "left");
            label->setFixedWidth(61);
            panes[i] = new Pane(i, label);
            connect(&panes[i]->worker, &QProcess::started, this, [this, i] {
                if (!deck->solo && cfg.value("paired", false).toBool())
                    panes[i]->command("paired 1");
            });
            panes[i]->ended = [this, i] {
                if (!deck->solo && cfg.value("paired", false).toBool())
                    panes[1 - i]->command("finish");
            };
            panes[i]->setMinimumWidth(165);
            split->addWidget(panes[i]);
            bar->addSpacing(2);
            bar->addWidget(label);
            bar->addWidget(meter(i));
            auto hear = button("Слышу", "Только мои наушники", true, true);
            bar->addWidget(hear);
            connect(hear, &QPushButton::toggled, this, [this, i, hear](bool on) {
                audio.listen[i] = on;
                hear->setText(on ? "Слышу" : "Без звука");
            });
            slider(bar, audio.gain[3 + i], i == 1);
            auto refresh = button("↻", "Заново открыть чат");
            refresh->setText("");
            refresh->setProperty("glyph", "refresh");
            bar->addWidget(refresh);
            connect(refresh, &QPushButton::clicked, this, [this, i] {
                silence();
                if (started)
                    panes[i]->start();
                else
                    boot();
            });
            if (i == 0)
                bar = deck->group("link", "Связь", 142);
            if (i == 0)
                for (int j = 0; j < 2; j++) {
                    cross[j] = button(j ? "Л ← П" : "Л → П",
                                      j ? "Правого слышит левый" : "Левого слышит правый", true);
                    bar->addWidget(cross[j]);
                    connect(cross[j], &QPushButton::toggled, this,
                            [this, j](bool on) { audio.cross[j] = on; });
                }
        }
        split->setSizes({500, 500});
        split->restoreState(cfg.value("ui/split").toByteArray());
        connect(split, &QSplitter::splitterMoved, this,
                [this] { cfg.setValue("ui/split", split->saveState()); });
        bar = deck->group("tools", "Управление", 245);
        auto panic = button("Заглушить", "Отключить голос и обе пересылки");
        panic->setObjectName("panic");
        bar->addWidget(panic);
        connect(panic, &QPushButton::clicked, this, [this] { silence(); });
        auto settings = button("⚙", "Микшер и настройки");
        settings->setText("");
        settings->setProperty("glyph", "settings");
        bar->addWidget(settings);
        connect(settings, &QPushButton::clicked, this, [this] { configure(); });
        auto customize = button("◈", "Оформление и темы");
        customize->setText("");
        customize->setProperty("glyph", "theme");
        auto move = button("⠿", "Изменить расположение и ширину блоков");
        move->setText("");
        move->setProperty("glyph", "layout");
        bar->addWidget(customize);
        bar->addWidget(move);
        deck->editButton = move;
        for (auto btn : {settings, customize, move}) {
            btn->setFixedWidth(34);
            btn->setAccessibleName(btn->toolTip());
        }
        connect(customize, &QPushButton::clicked, this, [this] { deck->customize(split); });
        auto editing = [this, editRow](bool on) {
            if (on && (deck->centered || deck->solo))
                return;
            editRow->setVisible(on);
            deck->toggleEdit(on);
        };
        connect(move, &QPushButton::clicked, this, [editing] { editing(true); });
        connect(done, &QPushButton::clicked, this, [editing] { editing(false); });
        new QShortcut(QKeySequence("Ctrl+E"), this, [this, editing] { editing(!deck->edit); });
        deck->finish();
        setSolo(cfg.value("solo", false).toBool());
        menu.addAction("Оформление", customize, &QPushButton::click);
        menu.addAction("Изменить панель", move, &QPushButton::click);
        new QShortcut(Qt::Key_F11, this, [this] { isFullScreen() ? showNormal() : showFullScreen(); });
        menu.addAction("Показать / скрыть", this, [this] { toggle(); });
        menu.addAction("Переключить микрофон", mic, &QPushButton::toggle);
        menu.addAction("Заглушить", this, [this] { silence(); });
        menu.addAction("Выход", qApp, &QApplication::quit);
        tray.setContextMenu(&menu);
        tray.show();
        connect(&tray, &QSystemTrayIcon::activated, this, [this](auto reason) {
            if (reason == QSystemTrayIcon::Trigger)
                toggle();
        });
        connect(&tick, &QTimer::timeout, this, [this] {
            bool visible = isVisible() && !isMinimized();
            if (audio.metering.load(std::memory_order_relaxed) != visible) {
                audio.metering.store(visible, std::memory_order_relaxed);
                tick.setInterval(visible ? 70 : 250);
            }
            for (int i = 0; visible && i < 3; i++) {
                if (deck->solo && i == 1)
                    continue;
                auto m = meters[i];
                m->setValue(std::max(m->value() * 3 / 4, int(std::sqrt(audio.peak[i].exchange(0) * 10.))));
            }
            for (int i = 0; i < 2; ++i)
                if (audio.normalize[i].exchange(false)) {
                    QTimer::singleShot(400, this, [this, i] {
                        if (!started)
                            return;
                        auto *p = new QProcess(this);
                        connect(p, &QProcess::finished, p, &QObject::deleteLater);
                        p->start("pactl",
                                 {"set-source-volume", i ? "duet.right.call" : "duet.left.call", "100%"});
                    });
                }
            if (audio.failed.exchange(false)) {
                ++generation;
                silence();
                started = false;
                setWindowTitle("Duet — ошибка PipeWire");
            }
        });
        tick.start(70);
        panes[1]->proxy = cfg.value("proxy").toString();
        if (!qApp->arguments().contains("--ui-test"))
            QTimer::singleShot(0, this, [this] { boot(); });
    }
    void boot() {
        started = false;
        int current = ++generation;
        silence();
        for (auto p : panes)
            p->stop();
        if (!audio.start(cfg.value("input").toString().toStdString(),
                         cfg.value("output").toString().toStdString())) {
            setWindowTitle("Duet — нет PipeWire");
            return;
        }
        QTimer::singleShot(100, this, [this, current] { checkDevices(current, 0); });
    }
    void checkDevices(int current, int attempt) {
        if (current != generation)
            return;
        struct Probe { int pending = 2; bool ready = true; };
        auto probe = std::make_shared<Probe>();
        auto check = [this, current, attempt, probe](QString type, QByteArray suffix) {
            queryAudio(this, {"list", "short", type}, [=, this](QByteArray entries) {
                if (current != generation)
                    return;
                probe->ready &= entries.contains("duet.left." + suffix) && entries.contains("duet.right." + suffix);
                if (--probe->pending)
                    return;
                if (probe->ready) {
                    startChats();
                } else if (attempt < 3) {
                    QTimer::singleShot(150 << attempt, this, [this, current, attempt] {
                        checkDevices(current, attempt + 1);
                    });
                } else {
                    setWindowTitle("Duet — проверьте PipeWire");
                }
            });
        };
        check("sources", "call");
        check("sinks", "play");
    }
    void startChats() {
        if (qEnvironmentVariableIsSet("DUET_TEST") && !qEnvironmentVariableIsSet("DUET_LIVE")) {
            for (auto b : cross)
                b->setChecked(true);
            for (auto &l : audio.listen)
                l = false;
        }
        panes[0]->start();
        if (!deck->solo)
            panes[1]->start();
        started = true;
    }
    void configure();
    void changeEvent(QEvent *e) override {
        QWidget::changeEvent(e);
        if (e->type() == QEvent::WindowStateChange && isMinimized() &&
            QSystemTrayIcon::isSystemTrayAvailable())
            hide();
    }
    ~Window() {
        silence();
        for (auto p : panes)
            p->stop();
        for (int i = 0; i < 5; i++)
            cfg.setValue("gain" + QString::number(i), int(audio.gain[i]));
    }
};
void Window::configure() {
    QDialog d(this);
    d.setWindowTitle("Duet  /  Микшер и настройки");
    d.setMinimumWidth(540);
    auto form = new QFormLayout(&d);
    form->setSpacing(12);
    auto designButton = button("Оформление и темы", "Изменить внешний вид");
    form->addRow("Интерфейс", designButton);
    auto solo = new QCheckBox("Один собеседник");
    solo->setChecked(deck->solo);
    solo->setToolTip("Оставить левый чат на всю ширину. Правый чат закроется.");
    form->addRow("Режим", solo);
    auto layoutChoice = new QComboBox;
    layoutChoice->addItems({"1 · Настраиваемая", "2 · По центру"});
    layoutChoice->setCurrentIndex(deck->centered ? 1 : 0);
    form->addRow("Раскладка панели", layoutChoice);
    connect(designButton, &QPushButton::clicked, &d, [this] { deck->customize(split); });
    auto paired = new QCheckBox("Завершать второй чат, если первый закончился");
    paired->setChecked(cfg.value("paired", false).toBool());
    paired->setToolTip("В обе стороны. Если в другой панели ещё идёт поиск, он остановится.");
    form->addRow("Связь чатов", paired);
    auto quiet = new QCheckBox("Убирать сигнал отключения для всех");
    quiet->setChecked(cfg.value("quietEnd", false).toBool());
    form->addRow("Уведомления", quiet);
    QStringList names = {"Левый → правому", "Правый → левому", "Мой голос"};
    for (int i : {2, 0, 1}) {
        auto row = new QHBoxLayout;
        slider(row, audio.gain[i]);
        form->addRow(names[i], row);
    }
    auto device = [&](QString type, QString key) {
        auto box = new QComboBox;
        box->addItem("Системное устройство", QString());
        auto current = cfg.value(key).toString();
        if (!current.isEmpty()) {
            box->addItem(current, current);
            box->setCurrentIndex(1);
        }
        queryAudio(box, {"-f", "json", "list", type}, [box, current](QByteArray data) {
            auto devices = QJsonDocument::fromJson(data);
            if (!devices.isArray())
                return;
            if (!current.isEmpty())
                box->setItemText(1, "Отключено · " + current);
            for (auto entry : devices.array()) {
                auto item = entry.toObject();
                auto name = item["name"].toString();
                if (name.isEmpty() || name.startsWith("duet.") || name.endsWith(".monitor"))
                    continue;
                auto label = item["description"].toString(name);
                if (name == current)
                    box->setItemText(1, label);
                else
                    box->addItem(label, name);
            }
        });
        box->setMaximumWidth(360);
        return box;
    };
    auto input = device("sources", "input"), output = device("sinks", "output");
    form->addRow("Микрофон", input);
    form->addRow("Наушники", output);
    auto key = new QComboBox;
    key->addItems({"", "F8", "F9", "F10", "CTRL + F8", "SHIFT + F8", "SUPER + F8", "SUPER + F9"});
    key->setCurrentText(cfg.value("key", "F8").toString());
    key->setToolTip("Пустая строка удаляет привязку Duet");
    form->addRow("Hyprland · mute", key);
    auto proto = new QComboBox;
    proto->addItems({"Напрямую", "SOCKS5", "HTTP"});
    QUrl old(panes[1]->proxy);
    proto->setCurrentIndex(old.isEmpty() ? 0 : old.scheme() == "http" ? 2 : 1);
    auto port = new QSpinBox;
    port->setRange(1, 65535);
    port->setValue(old.port(10808));
    port->setPrefix("127.0.0.1 : ");
    auto proxyRow = new QHBoxLayout;
    proxyRow->addWidget(proto);
    proxyRow->addWidget(port);
    form->addRow("Правый чат", proxyRow);
    auto note = new QLabel("Прокси не гарантирует смену IP для WebRTC. Звонок может не подключиться. При "
                           "смене сети или устройств соответствующие чаты перезапустятся.");
    note->setWordWrap(true);
    note->setStyleSheet("color:#a7acc1;font-weight:400");
    form->addRow(note);
    auto reset = new QHBoxLayout;
    for (int i = 0; i < 2; i++) {
        auto b = button(i ? "Сбросить правый" : "Сбросить левый", "Удалить данные профиля");
        reset->addWidget(b);
        connect(b, &QPushButton::clicked, &d, [&, i] {
            if (QMessageBox::question(&d, "Сброс", "Удалить cookies, кэш и данные этого чата?",
                                      QMessageBox::Yes | QMessageBox::No,
                                      QMessageBox::No) != QMessageBox::Yes)
                return;
            silence();
            panes[i]->stop();
            QDir dir(profileDir(i));
            if (dir.exists() && !dir.removeRecursively())
                QMessageBox::warning(&d, "Duet", "Не все данные удалены");
            if (started && (!i || !deck->solo))
                panes[i]->start();
        });
    }
    form->addRow("Профили", reset);
    auto save = button("Применить", "Микшер меняется сразу, остальные настройки после применения");
    form->addRow(save);
    connect(save, &QPushButton::clicked, &d, [&] {
        if (key->currentText() != cfg.value("key", "F8").toString()) {
            auto error = bindKey(key->currentText());
            if (!error.isEmpty()) {
                QMessageBox::warning(&d, "Hyprland", error);
                return;
            }
            cfg.setValue("key", key->currentText());
        }
        auto proxy = proto->currentIndex()
                         ? proto->currentText().toLower() + "://127.0.0.1:" + QString::number(port->value())
                         : QString();
        bool reload = proxy != panes[1]->proxy;
        bool devices = input->currentData().toString() != cfg.value("input").toString() ||
                       output->currentData().toString() != cfg.value("output").toString();
        cfg.setValue("input", input->currentData());
        cfg.setValue("output", output->currentData());
        cfg.setValue("paired", paired->isChecked());
        bool modeChanged = solo->isChecked() != deck->solo;
        if (modeChanged) {
            silence();
            cfg.setValue("solo", solo->isChecked());
            setSolo(solo->isChecked());
            if (deck->solo)
                panes[1]->stop();
        }
        deck->setCentered(layoutChoice->currentIndex() == 1);
        cfg.setValue("ui/centered", deck->centered);
        cfg.setValue("quietEnd", quiet->isChecked());
        for (auto p : panes) {
            p->command(quiet->isChecked() ? "quiet 1" : "quiet 0");
            p->command(!deck->solo && paired->isChecked() ? "paired 1" : "paired 0");
        }
        cfg.setValue("proxy", proxy);
        panes[1]->proxy = proxy;
        cfg.sync();
        d.accept();
        if (devices || !started)
            boot();
        else if (!deck->solo && (reload || modeChanged)) {
            silence();
            panes[1]->start();
        }
    });
    d.exec();
}
#include "ui-test.h"
int main(int argc, char **argv) {
    if (argc > 1 && QByteArray(argv[1]) == "--test")
        return Audio::test();
    umask(0077);
    bool uiTest = argc > 1 && QByteArray(argv[1]) == "--ui-test";
    qputenv("QT_QPA_PLATFORM", uiTest ? "offscreen" : "xcb");
    QCoreApplication::setApplicationName("Duet");
    QCoreApplication::setOrganizationName("Duet");
    bool test = qEnvironmentVariableIsSet("DUET_TEST");
    QString socket = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/duet-control";
    if (argc > 1 && QByteArray(argv[1]) == "--bind") {
        QCoreApplication app(argc, argv);
        auto error = bindKey("F8");
        if (!error.isEmpty()) {
            qWarning() << error;
            return 1;
        }
        QSettings().setValue("key", "F8");
        return 0;
    }
    if (argc > 1 && QByteArray(argv[1]) == "--mute") {
        QCoreApplication app(argc, argv);
        QLocalSocket s;
        s.connectToServer(socket);
        if (!s.waitForConnected(500))
            return 1;
        s.write("mute");
        s.waitForBytesWritten(500);
        return 0;
    }
    QApplication app(argc, argv);
    if (app.arguments().contains("--pane"))
        return browser(app);
    if (uiTest) {
        QTemporaryDir dir;
        if (!dir.isValid())
            return 1;
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        app.setStyle("Fusion");
        app.setStyleSheet(style);
        Window testWindow;
        return checkDeck(testWindow);
    }
    QLockFile lock(socket + ".lock");
    if (!lock.tryLock(0))
        return 1;
    QLocalServer server;
    QLocalServer::removeServer(socket);
    if (!server.listen(socket))
        return 2;
    app.setStyle("Fusion");
    app.setStyleSheet(style);
    if (app.arguments().contains("--intro-frames")) {
        QTemporaryDir frames(QDir::currentPath() + "/duet-frames-XXXXXX");
        if (!frames.isValid())
            return 1;
        frames.setAutoRemove(false);
        qInfo() << frames.path();
        Look look;
        QSettings settings;
        look.load(settings);
        for (int i = 0; i < 56; ++i) {
            QImage frame(960, 540, QImage::Format_RGB32);
            QPainter painter(&frame);
            drawIntro(painter, frame.size(), look, i / 55.);
            painter.end();
            frame.save(frames.path() + QString("/frame%1.png").arg(i, 3, 10, QChar('0')));
        }
        return 0;
    }
    Window window;
    QObject::connect(&server, &QLocalServer::newConnection, &window, [&] {
        while (auto s = server.nextPendingConnection()) {
            QObject::connect(s, &QLocalSocket::readyRead, s, [&, s] {
                if (s->readAll() == "mute")
                    window.mic->toggle();
            });
            QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
        }
    });

    if (test)
        QTimer::singleShot(45000, &app, &QApplication::quit);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &window, [&] {
        window.silence();
        for (auto p : window.panes)
            p->stop();
    });
    window.show();
    if (window.deck->look.intro)
        new Intro(&window, window.deck->look);
    return app.exec();
}
