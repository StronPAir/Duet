#pragma once
// Runs with temporary QSettings, without starting PipeWire or either browser.
static int checkDeck(Window &w) {
    auto d = w.deck;
    w.show();
    auto refresh = [&] {
        QCoreApplication::processEvents();
        d->arrange();
        QCoreApplication::processEvents();
    };
    auto snapshot = [&](QString name) {
        auto path = qEnvironmentVariable("DUET_SNAPSHOTS");
        if (!path.isEmpty())
            d->grab().save(path + "/" + name + ".png");
    };
    for (int width : {1904, 934, 800}) {
        w.resize(width, 720);
        refresh();
        for (auto &block : d->blocks)
            if (!d->rect().contains(block.box->geometry()))
                return 2;
        snapshot(QString::number(width));
    }
    w.resize(934, 720);
    d->toggleEdit(true);
    refresh();
    snapshot("edit");
    auto drag = [&](QPoint from, QPoint to) {
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease}) {
            QPoint pt = type == QEvent::MouseButtonPress ? from : to;
            QMouseEvent ev(
                type, pt, d->mapToGlobal(pt), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(d->overlay, &ev);
        }
    };
    auto first = d->blocks[0].box;
    drag(first->geometry().center(), d->blocks[1].box->geometry().center());
    if (d->blocks[1].box != first)
        return 3;
    int before = first->width();
    auto edge = first->geometry().topRight() + QPoint(-6, 15);
    drag(edge, edge + QPoint(60, 0));
    if (first->width() != before + 60)
        return 4;
    d->toggleEdit(false);
    d->look.shape = 3;
    d->look.icons = 1;
    d->apply();
    refresh();
    snapshot("cut");
    if (first->mask().isEmpty())
        return 5;
    d->save();
    if (w.cfg.value("ui/order").toStringList()[1] != "run")
        return 6;
    QTimer::singleShot(100, [] {
        if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            auto path = qEnvironmentVariable("DUET_SNAPSHOTS");
            if (!path.isEmpty())
                dialog->grab().save(path + "/theme.png");
            dialog->reject();
        }
    });
    d->customize(w.split);
    return 0;
}
