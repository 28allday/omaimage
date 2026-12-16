// The marching ants' crawl: a timer on the interface thread that asks the engine to repaint the
// overlay while there is a selection to draw. The engine itself has no event loop.
#include <QCoreApplication>
#include <QTimer>

extern "C" {
int oma_core_overlay_tick(void);
void oma_core_set_overlay_ticker(void (*ticker)(void));
}

namespace {

void start() {
    static QTimer *timer = nullptr;
    if (timer || !QCoreApplication::instance()) return;
    timer = new QTimer(QCoreApplication::instance());
    timer->setInterval(120);
    QObject::connect(timer, &QTimer::timeout, [] { oma_core_overlay_tick(); });
    timer->start();
}

[[maybe_unused]] const int registered = (oma_core_set_overlay_ticker(&start), 0);

}  // namespace
