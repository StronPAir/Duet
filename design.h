#pragma once
#include <QtWidgets>
#include <cmath>

struct Look {
    QColor bg{"#10111b"}, a{"#bd9aff"}, b{"#5ce5cf"};
    int shape = 1, height = 48, icons = 0;
    bool intro = true;
    QColor ink() const { return bg.lightness() < 140 ? QColor("#f5f4fc") : QColor("#171625"); }
    QColor tint(double k) const {
        auto c = ink();
        return QColor::fromRgbF(bg.redF() * (1 - k) + c.redF() * k, bg.greenF() * (1 - k) + c.greenF() * k,
                                bg.blueF() * (1 - k) + c.blueF() * k);
    }
    int radius() const { return QList<int>{1, 9, 16, 0, 13}.at(shape); }
    void load(QSettings &s) {
        bg = s.value("ui/bg", bg).value<QColor>();
        a = s.value("ui/a", a).value<QColor>();
        b = s.value("ui/b", b).value<QColor>();
        icons = qBound(0, s.value("ui/icons", 0).toInt(), 2);
        shape = qBound(0, s.value("ui/shape", 1).toInt(), 4);
        height = qBound(44, s.value("ui/height", 48).toInt(), 72);
        intro = s.value("ui/intro", true).toBool();
    }
    void save(QSettings &s) const {
        s.setValue("ui/bg", bg);
        s.setValue("ui/a", a);
        s.setValue("ui/b", b);
        s.setValue("ui/icons", icons);
        s.setValue("ui/shape", shape);
        s.setValue("ui/height", height);
        s.setValue("ui/intro", intro);
    }
};

inline void drawIntro(QPainter &p, QSize size, const Look &l, double t) {
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(QRect(QPoint(), size), l.bg);
    p.translate(size.width() / 2., size.height() / 2.);
    double scale = qMin(size.width() / 900., size.height() / 460.);
    p.scale(scale, scale);
    auto ease = [](double k) {
        k = std::clamp(k, 0., 1.);
        return k * k * (3 - 2 * k);
    };
    double reveal = ease((t - .32) * 2.5), fade = 1 - ease((t - .85) / .15);
    p.setOpacity(fade);
    QRadialGradient halo(0, -25, 335);
    QColor c = l.a;
    c.setAlpha(38);
    halo.setColorAt(0, c);
    c.setAlpha(0);
    halo.setColorAt(1, c);
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawEllipse(QPointF(0, -25), 335, 335);
    for (int side : {-1, 1}) {
        QColor col = side < 0 ? l.a : l.b;
        for (int i = 0; i < 78; i++) {
            double d = i / 77., x = side * (45 + 440 * d), phase = 12 * d + 14 * t;
            double pulse = std::exp(-std::pow((d - 1 + ease(t * 1.9)) * 3.6, 2));
            double h = 1 + 55 * pulse * (.24 + .76 * std::abs(std::sin(phase) * std::cos(phase * 1.73)));
            p.setOpacity(fade * (1 - d) * (.21 + .79 * pulse) * (1 - .9 * reveal));
            p.setBrush(col);
            p.drawRoundedRect(QRectF(x - 1.6, -25 - h, 3.2, h * 2), 1.6, 1.6);
        }
    }
    const double levels[] = {13, 33, 22, 40, 16};
    for (int i = 0; i < 5; i++) {
        double h = levels[i] * ease(4 * t - i * .18) * (1 + .3 * std::sin(23 * t + i) * (1 - reveal));
        p.setOpacity(fade * ease(t * 6));
        p.setBrush(i < 3 ? l.a : l.b);
        p.drawRoundedRect(QRectF((i - 2) * 15 - 5, -25 - h, 10, 2 * h), 5, 5);
    }
    p.setOpacity(fade * reveal);
    QFont f("Inter");
    f.setPixelSize(34);
    f.setWeight(QFont::Bold);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 7);
    p.setFont(f);
    p.setPen(l.ink());
    p.drawText(QRectF(-196, 25 + 12 * (1 - reveal), 400, 56), Qt::AlignCenter, "DUET");
}

struct Intro : QWidget {
    Look look;
    QElapsedTimer clock;
    QTimer frames;
    Intro(QWidget *owner, Look l) : QWidget(owner), look(l) {
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_DeleteOnClose);
        setGeometry(owner->rect());
        owner->installEventFilter(this);
        show();
        raise();
        clock.start();
        connect(&frames, &QTimer::timeout, this, [this] {
            if (clock.elapsed() >= 1850)
                close();
            else
                update();
        });
        frames.start(16);
    }
    bool eventFilter(QObject *o, QEvent *e) override {
        if (e->type() == QEvent::Resize)
            setGeometry(parentWidget()->rect());
        if (e->type() == QEvent::KeyPress)
            close();
        return QWidget::eventFilter(o, e);
    }
    void mousePressEvent(QMouseEvent *) override { close(); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        drawIntro(p, size(), look, clock.elapsed() / 1850.);
    }
};

struct Deck : QWidget {
    QSettings &cfg;
    Look look;
    struct Block {
        QString id, title;
        QWidget *box;
        int base;
        int extra = 0;
    };
    QList<Block> blocks;
    QStringList original;
    bool centered = false, solo = false;
    QWidget *branding = nullptr, *editButton = nullptr;
    void setCentered(bool on) {
        centered = on;
        branding->setVisible(!on);
        editButton->setVisible(!on && !solo);
        arrange();
    }
    bool edit = false, ready = false, stretch = false;
    int active = -1, offset = 0, under = -1;
    QPoint origin;
    QWidget *overlay;
    struct Glass : QWidget {
        Deck *deck;
        Glass(Deck *d) : QWidget(d), deck(d) {
            setMouseTracking(true);
            hide();
        }
        void paintEvent(QPaintEvent *) override {
            auto &d = *deck;
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            for (int i = 0; i < d.blocks.size(); ++i) {
                auto &b = d.blocks[i];
                auto r = b.box->geometry().adjusted(1, 1, -1, -1);
                QColor color = (d.active == i || d.under == i) ? d.look.b : d.look.a;
                p.setPen(QPen(color, 1.5, Qt::DashLine));
                p.setBrush(d.look.tint(.08));
                p.drawRoundedRect(r, 8, 8);
                p.setPen(d.look.ink());
                p.drawText(r, Qt::AlignCenter, b.title);
                p.setPen(color);
                p.drawText(r.adjusted(8, 0, -8, 0), Qt::AlignLeft | Qt::AlignVCenter, "⠿");
                p.drawText(r.adjusted(8, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, "↔");
            }
        }
        int hit(QPoint pt) {
            for (int i = 0; i < deck->blocks.size(); i++)
                if (deck->blocks[i].box->geometry().contains(pt))
                    return i;
            return -1;
        }
        void mousePressEvent(QMouseEvent *e) override {
            auto &d = *deck;
            if (e->button() != Qt::LeftButton)
                return;
            d.origin = e->pos();
            d.active = hit(e->pos());
            if (d.active < 0)
                return;
            auto &b = d.blocks[d.active];
            d.offset = b.box->width() - b.base;
            d.stretch = b.box->geometry().right() - e->pos().x() < 26;
            setCursor(d.stretch ? Qt::SizeHorCursor : Qt::ClosedHandCursor);
            update();
        }
        void mouseMoveEvent(QMouseEvent *e) override {
            auto &d = *deck;
            d.under = hit(e->pos());
            if (d.active >= 0 && d.stretch) {
                auto &b = d.blocks[d.active];
                b.extra = qBound(-200, d.offset + e->pos().x() - d.origin.x(), 600);
                d.arrange();
            } else if (d.active < 0)
                setCursor(d.under < 0 ? Qt::ArrowCursor
                          : d.blocks[d.under].box->geometry().right() - e->pos().x() < 26
                              ? Qt::SizeHorCursor
                              : Qt::OpenHandCursor);
            update();
        }
        void mouseReleaseEvent(QMouseEvent *e) override {
            auto &d = *deck;
            int i = hit(e->pos());
            if (!d.stretch && d.active >= 0 && i >= 0)
                d.blocks.move(d.active, i);
            d.active = d.under = -1;
            d.arrange();
            d.save();
            update();
        }
    };
    Deck(QSettings &s) : cfg(s), overlay(new Glass(this)) {
        look.load(cfg);
        setObjectName("deck");
        setAttribute(Qt::WA_StyledBackground);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    QHBoxLayout *group(QString id, QString title, int base) {
        auto w = new QWidget(this);
        w->setObjectName("unit");
        auto row = new QHBoxLayout(w);
        row->setContentsMargins(6, 4, 6, 4);
        row->setSpacing(6);
        blocks.append({id, title, w, base, cfg.value("ui/width/" + id, 0).toInt()});
        original << id;
        return row;
    }
    void save() {
        QStringList ids;
        for (auto &b : blocks) {
            ids << b.id;
            cfg.setValue("ui/width/" + b.id, b.extra);
        }
        cfg.setValue("ui/order", ids);
        look.save(cfg);
    }
    void sort(QStringList ids) {
        for (int i = 0; i < ids.size() && i < blocks.size(); i++)
            for (int j = i; j < blocks.size(); j++)
                if (blocks[j].id == ids[i]) {
                    blocks.move(j, i);
                    break;
                }
    }
    void finish() {
        setCentered(cfg.value("ui/centered", false).toBool());
        sort(cfg.value("ui/order").toStringList());
        ready = true;
        apply();
    }
    void toggleEdit(bool on) {
        edit = on;
        active = under = -1;
        overlay->setVisible(on);
        overlay->raise();
        arrange();
    }
    void resizeEvent(QResizeEvent *) override { arrange(); }
    void arrange() {
        if (!ready)
            return;
        int available = qMax(width() - 16, 1), y = 5;
        const int h = look.height;
        auto place = [&](Block &b, int x, int w) {
            b.box->setGeometry(x, y, w, h);
            if (look.shape == 3) {
                QPolygon poly;
                poly << QPoint(10, 0) << QPoint(w, 0) << QPoint(w, h - 10) << QPoint(w - 10, h)
                     << QPoint(0, h) << QPoint(0, 10);
                b.box->setMask(QRegion(poly));
            } else
                b.box->clearMask();
        };
        if (centered || solo) {
            QHash<QString, Block *> byId;
            for (auto &b : blocks)
                byId.insert(b.id, &b);
            auto span = [&](QString id) {
                auto b = byId.value(id);
                return qMax(b->box->minimumSizeHint().width(), id == "run" ? 270 : b->base);
            };
            auto row = [&](QStringList ids) {
                int total = -6;
                for (auto id : ids)
                    total += span(id) + 6;
                int x = 8 + qMax(0, (available - total) / 2);
                for (auto id : ids) {
                    int w = qMin(available, span(id));
                    if (x + w > available + 8) {
                        y += h + 5;
                        x = 8;
                    }
                    place(*byId[id], x, w);
                    x += w + 6;
                }
                y += h + 5;
            };
            if (solo) {
                row({"mic", "run", "left", "tools"});
                if (height() != y)
                    setFixedHeight(y);
                return;
            }
            int center = width() / 2, run = span("run");
            int left = center - run / 2, right = left + run;
            int channel = qMax(span("left"), span("right"));
            int side = qMax(span("mic"), span("link") + 6 + span("tools"));
            bool single = left - 8 >= side + channel + 12;
            if (left - 8 >= channel + 6) {
                int w = left - 8 - 6 - (single ? side + 6 : 0);
                place(*byId["left"], left - 6 - w, w);
                place(*byId["run"], left, run);
                place(*byId["right"], right + 6, w);
                if (single) {
                    place(*byId["mic"], 8, side);
                    place(*byId["link"], right + w + 12, span("link"));
                    place(*byId["tools"], right + w + 18 + span("link"), side - span("link") - 6);
                }
                y += h + 5;
            } else {
                row({"run"});
                row({"left", "right"});
            }
            if (!single)
                row({"mic", "link", "tools"});
        } else for (int i = 0; i < blocks.size();) {
            int used = 0, j = i;
            QList<int> sizes;
            while (j < blocks.size()) {
                auto &b = blocks[j];
                int w = qMin(available, qMax(b.box->minimumSizeHint().width(), b.base + b.extra));
                if (j > i && used + w + 6 > available)
                    break;
                used += w + (j == i ? 0 : 6);
                sizes << w;
                ++j;
            }
            if (!edit) {
                QList<int> flexible;
                for (int k = i; k < j; k++)
                    if ((blocks[k].id == "left" || blocks[k].id == "right") && !blocks[k].extra)
                        flexible << k - i;
                if (!flexible.isEmpty())
                    for (int k : flexible)
                        sizes[k] += (available - used) / flexible.size();
            }
            int x = 8;
            for (int k = i; k < j; k++) {
                auto &b = blocks[k];
                int w = sizes[k - i];
                place(b, x, w);
                x += w + 6;
            }
            y += h + 5;
            i = j;
        }
        if (height() != y)
            setFixedHeight(y);
        overlay->setGeometry(rect());
        overlay->update();
    }
    QIcon glyph(QString id) {
        QPixmap pm(40, 40);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.scale(2, 2);
        p.setRenderHint(QPainter::Antialiasing);
        bool round = look.icons != 1;
        p.setPen(QPen(id == "theme" ? look.a : look.ink(), look.icons == 2 ? 2.45 : 1.55, Qt::SolidLine,
                      round ? Qt::RoundCap : Qt::SquareCap, round ? Qt::RoundJoin : Qt::MiterJoin));
        if (id == "settings") {
            for (int i = 0; i < 3; i++) {
                int y = 4 + i * 6, x = i == 1 ? 13 : 7;
                p.drawLine(2, y, x - 2, y);
                p.drawLine(x + 2, y, 18, y);
                p.drawRoundedRect(QRectF(x - 2, y - 2, 4, 4), round ? 2 : 0, round ? 2 : 0);
            }
        } else if (id == "theme") {
            QPolygonF shape;
            shape << QPointF(10, 2) << QPointF(18, 10) << QPointF(10, 18) << QPointF(2, 10);
            p.drawPolygon(shape);
            p.setBrush(look.a);
            p.drawEllipse(QPointF(10, 10), 2, 2);
        } else if (id == "layout") {
            for (int x : {3, 12})
                for (int y : {3, 12})
                    p.drawRoundedRect(QRectF(x, y, 5, 5), round ? 1.6 : 0, round ? 1.6 : 0);
        } else {
            p.drawArc(QRectF(3, 3, 14, 14), 45 * 16, 283 * 16);
            p.drawLine(15, 1, 15, 6);
            p.drawLine(10, 6, 15, 6);
        }
        return QIcon(pm);
    }
    void apply() {
        for (auto btn : findChildren<QPushButton *>()) {
            auto id = btn->property("glyph").toString();
            if (!id.isEmpty()) {
                btn->setIcon(glyph(id));
                btn->setIconSize(QSize(18, 18));
            }
        }
        auto &l = look;
        QString edge = QString("border-radius:%1px;").arg(l.radius());
        if (l.shape == 4)
            edge += "border-top-right-radius:2px;border-bottom-left-radius:2px;";
        auto contrast = [](QColor c) { return c.lightness() > 130 ? "#111320" : "#ffffff"; };
        for (auto b : blocks)
            if (b.id != "left" && b.id != "right")
                for (auto btn : b.box->findChildren<QPushButton *>())
                    if (!btn->text().isEmpty() && btn->objectName() != "mic")
                        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setStyleSheet(QString(R"CSS(
        QWidget#deck {background:%1;}
        QWidget#unit {background:%2;border:1px solid %3;%4}
        QLabel {color:%5;background:transparent;}
        QLabel#left,QLabel#right {font-size:11px;letter-spacing:1px;color:%6;}
        QLabel#right {color:%7;}
        QPushButton,QComboBox {background:%8;border:1px solid %3;color:%5;min-height:18px;padding:5px 7px;%4}
        QPushButton:hover,QComboBox:hover {border-color:%6;}
        QPushButton:checked {background:%7;color:%10;border-color:%7;}
        QPushButton#start {background:%6;color:%9;border-color:%6;padding:6px 10px;}
        QPushButton#start:hover {border-color:%5;}
        QPushButton#mic {background:#462532;color:#ffabb8;border-color:#783e52;}
        QPushButton#mic:checked {background:%7;color:%10;border-color:%7;}
        QPushButton#panic, QPushButton#finishBoth {color:#ffb1be;background:#422432;}
        QComboBox#target {color:%5;background:%8;border-color:%3;}
        QSlider {background:transparent;}
        QSlider::groove:horizontal {background:%3;}
        QSlider::sub-page:horizontal {background:%6;}
        QSlider#right::sub-page:horizontal {background:%7;}
        QProgressBar::chunk {background:%7;}
        )CSS")
                          .arg(l.bg.name(), l.tint(.052).name(), l.tint(.15).name(), edge, l.ink().name(),
                               l.a.name(), l.b.name(), l.tint(.105).name(), contrast(l.a), contrast(l.b)));
        arrange();
        QTimer::singleShot(0, this, [this] { arrange(); });
    }
    void customize(QSplitter *split);
};
inline void Deck::customize(QSplitter *split) {
    QDialog d(window());
    d.setWindowTitle("Duet  /  Оформление");
    d.setMinimumWidth(475);
    QFormLayout form(&d);
    form.setSpacing(14);
    form.setContentsMargins(22, 20, 22, 20);
    auto heading = new QLabel("Оформление");
    heading->setStyleSheet("font-size:22px;font-weight:700");
    form.addRow(heading);
    auto old = look;
    auto layout = blocks;
    auto ratio = split->sizes();
    auto icons = new QComboBox;
    icons->addItems({"Мягкие", "Угловатые", "Жирные"});
    auto shapes = new QComboBox;
    shapes->addItems({"Углы", "Скругление", "Капсулы", "Срезы", "Лепестки"});
    auto heightBox = new QSlider(Qt::Horizontal);
    heightBox->setRange(44, 72);
    auto enabled = new QCheckBox("Анимация при запуске");
    auto palettes = new QHBoxLayout;
    form.addRow("Темы", palettes);
    auto colors = new QHBoxLayout;
    form.addRow("Цвета", colors);
    QList<QPushButton *> chips;
    auto sync = [&] {
        icons->setCurrentIndex(look.icons);
        shapes->setCurrentIndex(look.shape);
        heightBox->setValue(look.height);
        enabled->setChecked(look.intro);
        int i = 0;
        for (auto c : {look.bg, look.a, look.b}) {
            auto btn = chips[i++];
            btn->setStyleSheet(QString("background:%1;color:%2;border:1px solid #686779")
                                   .arg(c.name(), c.lightness() < 130 ? "white" : "#151621"));
        }
        apply();
    };
    for (auto name : QStringList{"Фон", "Акцент", "Связь"}) {
        auto btn = new QPushButton(name);
        int i = chips.size();
        chips << btn;
        colors->addWidget(btn);
        connect(btn, &QPushButton::clicked, &d, [&, i] {
            auto &c = i == 0 ? look.bg : i == 1 ? look.a : look.b;
            auto next = QColorDialog::getColor(c, &d, "Цвет панели", QColorDialog::DontUseNativeDialog);
            if (next.isValid()) {
                c = next;
                sync();
            }
        });
    }
    auto preset = [&](QString label, QColor bg, QColor a, QColor b) {
        auto btn = new QPushButton(label);
        palettes->addWidget(btn);
        btn->setStyleSheet("border-bottom:3px solid " + a.name());
        connect(btn, &QPushButton::clicked, &d, [&, bg, a, b] {
            look.bg = bg;
            look.a = a;
            look.b = b;
            sync();
        });
    };
    preset("Ирис", "#10111b", "#bd9aff", "#5ce5cf");
    preset("Закат", "#20131d", "#ff987e", "#ffc767");
    preset("Лёд", "#081827", "#7bc5ff", "#96f6da");
    preset("День", "#e9edf5", "#6040d5", "#127366");
    form.addRow("Форма кнопок", shapes);
    form.addRow("Иконки", icons);
    form.addRow("Высота блоков", heightBox);
    connect(icons, &QComboBox::currentIndexChanged, &d, [&](int i) {
        look.icons = i;
        apply();
    });
    connect(shapes, &QComboBox::currentIndexChanged, &d, [&](int i) {
        look.shape = i;
        apply();
    });
    connect(heightBox, &QSlider::valueChanged, &d, [&](int n) {
        look.height = n;
        apply();
    });
    auto introLine = new QHBoxLayout;
    introLine->addWidget(enabled);
    auto demo = new QPushButton("Предпросмотр");
    introLine->addWidget(demo);
    form.addRow(introLine);
    connect(demo, &QPushButton::clicked, &d, [&] { new Intro(&d, look); });
    auto reset = new QPushButton("Сбросить оформление и раскладку");
    form.addRow(reset);
    connect(reset, &QPushButton::clicked, &d, [&] {
        look = Look{};
        sort(original);
        for (auto &b : blocks)
            b.extra = 0;
        split->setSizes({500, 500});
        sync();
    });
    auto actions = new QHBoxLayout;
    auto cancel = new QPushButton("Отмена");
    auto ok = new QPushButton("Сохранить");
    actions->addStretch();
    actions->addWidget(cancel);
    actions->addWidget(ok);
    ok->setObjectName("start");
    form.addRow(actions);
    connect(ok, &QPushButton::clicked, &d, &QDialog::accept);
    connect(cancel, &QPushButton::clicked, &d, &QDialog::reject);
    sync();
    if (d.exec() == QDialog::Accepted) {
        look.intro = enabled->isChecked();
        save();
        cfg.setValue("ui/split", split->saveState());
    } else {
        look = old;
        blocks = layout;
        split->setSizes(ratio);
        apply();
    }
}
