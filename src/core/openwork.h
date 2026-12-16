#pragma once
#include <cstdint>
#include <functional>
#include <utility>

namespace oma::core {

// Interactive opens lend the decoder a synchronous dispatcher. Only detached
// data may enter a task. The owner waits for it while servicing the window,
// then publishes the result on the document thread. Batch and native callers
// keep their ordinary inline execution and have no UI dependency.
class OpenWork {
public:
    enum Stage { Reading, Layers, Colour, Developing, Preparing, Composing, Display };
    using Task = std::function<void()>;
    using Dispatch = std::function<void(Stage, const Task &)>;

    OpenWork(bool layers, Dispatch dispatch)
        : previous(current), asLayers(layers), dispatch(std::move(dispatch)) { current = this; }
    ~OpenWork() { current = previous; }
    OpenWork(const OpenWork &) = delete;
    OpenWork &operator=(const OpenWork &) = delete;

    static bool active() { return current != nullptr; }
    static bool importingLayers() { return current && current->asLayers; }
    static bool rasterFits(int64_t w, int64_t h) {
        return w > 0 && h > 0 && w <= 100000 && h <= 100000 && w * h <= 268435456;
    }
    static int rejectRasterSize() {
        if (current) current->oversize = true;
        return 1;
    }
    bool rasterTooLarge() const { return oversize; }
    static void run(Stage stage, const Task &task) {
        if (current) current->dispatch(stage, task);
        else task();
    }
    // Display colour and device work must stay on the owner thread. Give
    // the window a turn between bounded regions of the finished document.
    static void displayStep() {
        if (current) current->dispatch(Display, {});
    }

private:
    inline static thread_local OpenWork *current = nullptr;
    OpenWork *previous;
    bool asLayers, oversize = false;
    Dispatch dispatch;
};

}  // namespace oma::core
