#pragma once
#include <QGuiApplication>
#include <QQuickWindow>
#include <QQuickItem>
#include <QScreen>
#include <QTimer>
#include <QVariantMap>

// Wayland compositors own final placement; this bounds requested/restored
// geometry and recovers windows when a screen disappears or its work area shrinks.
static QVariantMap constrainPanelGeometry(QVariantMap state) {
    const auto screens=QGuiApplication::screens();
    if(screens.isEmpty())return state;
    QScreen *screen=QGuiApplication::primaryScreen();
    for(auto *candidate:screens)if(candidate->name()==state.value("screen").toString()) {screen=candidate;break;}
    const QRect area=screen->availableGeometry();
    const int width=qBound(240,state.value("width",340).toInt(),qMax(240,area.width()));
    const int height=qBound(180,state.value("height",460).toInt(),qMax(180,area.height()-32));
    state["width"]=width;state["height"]=height;
    state["x"]=qBound(area.left(),state.value("x",area.left()).toInt(),qMax(area.left(),area.right()-width+1));
    state["y"]=qBound(area.top()+24,state.value("y",area.top()+24).toInt(),qMax(area.top()+24,area.bottom()-height+1));
    state["screen"]=screen->name();return state;
}

// Quick modal popups belong to one scene. Prevent a second panel window
// from editing the document behind a modal editor in another scene.
class PanelModalGuard final : public QObject {
    QQuickWindow *m_panel, *m_owner;
public:
    PanelModalGuard(QQuickWindow *panel,QQuickWindow *owner):QObject(panel),m_panel(panel),m_owner(owner) {panel->installEventFilter(this);}
    bool eventFilter(QObject *,QEvent *event) override {
        switch(event->type()) {
        case QEvent::ShortcutOverride:case QEvent::KeyPress:case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:case QEvent::Wheel:case QEvent::TouchBegin:case QEvent::DragEnter:case QEvent::Drop:break;
        default:return false;
        }
        for(auto *object:m_owner->findChildren<QObject *>()) {
            if(!object->inherits("QQuickPopup") || !object->property("visible").toBool() || !object->property("modal").toBool())continue;
            auto *parent=object->property("parent").value<QQuickItem *>();
            auto *window=parent ? parent->window() : m_owner;
            if(!window || window==m_panel)continue;
            if(event->type()!=QEvent::ShortcutOverride) {window->raise();window->requestActivate();}
            event->accept();return true;
        }
        return false;
    }
};

static void attachPanelWindow(QQuickWindow *panel,QQuickWindow *owner) {
    if(!panel || !owner || panel->property("panelWindowAttached").toBool())return;
    panel->setProperty("panelWindowAttached",true);
    if(!owner->property("panelModalGuardAttached").toBool()) {
        owner->setProperty("panelModalGuardAttached",true);
        new PanelModalGuard(owner,owner);
    }
    panel->setTransientParent(owner);
    new PanelModalGuard(panel,owner);
    oma::gpu::guardQuickWindow(panel);
    auto recover=[panel] {
        const auto safe=constrainPanelGeometry({{"x",panel->x()},{"y",panel->y()},{"width",panel->width()},
            {"height",panel->height()},{"screen",panel->screen() ? panel->screen()->name() : QString()}});
        panel->setGeometry(safe["x"].toInt(),safe["y"].toInt(),safe["width"].toInt(),safe["height"].toInt());
    };
    auto watch=[panel,recover](QScreen *screen) {
        QObject::connect(screen,&QScreen::availableGeometryChanged,panel,[recover] {recover();});
    };
    for(auto *screen:QGuiApplication::screens())watch(screen);
    QObject::connect(qGuiApp,&QGuiApplication::screenAdded,panel,[watch,recover](QScreen *screen) {watch(screen);recover();});
    QObject::connect(qGuiApp,&QGuiApplication::screenRemoved,panel,[panel,recover](QScreen *removed) {
        // On Wayland a compositor can move the *workspace* to the surviving
        // output without making it visible. Qt still reports the new screen.
        // Remap only tools stranded by this unplug, after Qt has migrated
        // their surfaces. Keep the existing QQuickWindow and editor objects.
        const bool remap = QGuiApplication::platformName().startsWith("wayland") &&
                           panel->screen() == removed && panel->isVisible();
        QTimer::singleShot(0,panel,[panel,recover,remap] {
            recover();
            if (remap && panel->isVisible() && panel->visibility() != QWindow::Minimized &&
                panel->transientParent() && panel->transientParent()->isExposed() &&
                !QGuiApplication::screens().isEmpty()) {
                panel->hide();
                panel->show();
            }
        });
    });
    QObject::connect(panel,&QWindow::screenChanged,panel,[panel,recover] {QTimer::singleShot(0,panel,recover);});
}
