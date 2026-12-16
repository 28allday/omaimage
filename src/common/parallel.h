#pragma once

#include <algorithm>
#include <atomic>
#include <thread>
#include <exception>
#include <mutex>
#include <system_error>
#include <vector>

namespace oma {

// Tile I/O can fail on a worker. Join the whole job before reporting the
// first failure to the caller, so no worker outlives the caller's buffers.
template <class F> void runWorkers(unsigned count, F &&body) {
    if (count <= 1) return body();
    std::exception_ptr error;
    std::once_flag first;
    auto run = [&] {
        try { body(); }
        catch (...) { std::call_once(first, [&] { error = std::current_exception(); }); }
    };
    std::vector<std::thread> pool;
    pool.reserve(count - 1);
    for (unsigned t = 1; t < count; ++t) {
        try { pool.emplace_back(run); }
        catch (const std::system_error &) { break; } // share the queue with fewer threads
    }
    run();
    for (auto &thread : pool) thread.join();
    if (error) std::rethrow_exception(error);
}

// body(row) for rows 0 .. count - 1. Group short rows, or request one large job per worker.
template <class F> void eachRow(int count, F &&body, bool parallel = true, int rowsPerWorker = 4) {
    const int threads = parallel ? std::clamp(int(std::thread::hardware_concurrency()), 1, std::max(1, count / std::max(1, rowsPerWorker))) : 1;
    if (threads <= 1) {
        for (int y = 0; y < count; ++y) body(y);
        return;
    }
    std::atomic<int> next{0};
    runWorkers(threads, [&] {
        for (int y; (y = next.fetch_add(1)) < count;) body(y);
    });
}

}  // namespace oma
