#pragma once

#include <QEventLoop>
#include <QSemaphore>
#include <QThreadPool>
#include <functional>
#include <utility>

// Consecutive writes from an owner must reach disk in the same order. The
// pool also drains outstanding work when that owner is destroyed.
class FileCommitQueue {
public:
    FileCommitQueue() { pool.setMaxThreadCount(1); }
    void submit(std::function<void()> write) { pool.start(std::move(write)); }
    void finish() { pool.waitForDone(); }

    // Keep durability barriers synchronous for the caller while the GUI
    // dispatches paint and progress events, excluding new input gestures.
    bool wait(const std::function<bool()> &write) {
        QEventLoop events;
        QSemaphore finished;
        bool ok = false;
        submit([&] {
            ok = write();
            QMetaObject::invokeMethod(&events, &QEventLoop::quit, Qt::QueuedConnection);
            finished.release();
        });
        events.exec(QEventLoop::ExcludeUserInputEvents);
        // Application shutdown can end the event loop before the write returns.
        finished.acquire();
        return ok;
    }
private:
    QThreadPool pool;
};
