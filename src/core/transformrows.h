#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace oma::core::transform::detail {

// One synchronous job borrows the pool. Other callers, including nested jobs,
// can make progress on their own thread without waiting for that borrower.
class RowWorkers {
public:
    explicit RowWorkers(unsigned concurrency = std::thread::hardware_concurrency())
        : limit_(std::clamp(concurrency, 1u, 64u)) {}
    RowWorkers(const RowWorkers &) = delete;
    RowWorkers &operator=(const RowWorkers &) = delete;

    ~RowWorkers() {
        std::lock_guard owner(ownerMutex_);
        {
            std::lock_guard state(stateMutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto &worker : workers_) worker.join();
    }

    void run(int count, const std::function<void(int)> &body) {
        if (count <= 0) return;
        auto serial = [&] {
            for (int row = 0; row < count; ++row) body(row);
        };
        if (count < 32 || limit_ == 1) {
            serial();
            return;
        }
        std::unique_lock owner(ownerMutex_, std::try_to_lock);
        if (!owner.owns_lock()) {
            serial();
            return;
        }

        Job job(count, body);
        {
            std::unique_lock state(stateMutex_);
            const unsigned wanted = std::min(limit_, unsigned(count)) - 1;
            while (workers_.size() < wanted) {
                // Pass the current generation to a newly started worker: it
                // must not consume an old, already completed stack-local job.
                const auto seen = generation_;
                try {
                    workers_.emplace_back([this, seen] { workerLoop(seen); });
                } catch (const std::exception &) {
                    // Existing workers and the caller remain usable if another
                    // thread or its bookkeeping cannot be allocated.
                    break;
                }
            }
            if (workers_.empty()) {
                state.unlock();
                serial();
                return;
            }
            active_ = &job;
            remaining_ = workers_.size();
            ++generation_;
        }
        ready_.notify_all();
        execute(job);
        {
            std::unique_lock state(stateMutex_);
            done_.wait(state, [&] { return remaining_ == 0; });
            active_ = nullptr;
        }
        if (job.error) std::rethrow_exception(job.error);
    }

private:
    struct Job {
        Job(int n, const std::function<void(int)> &fn) : count(n), body(fn) {}
        int count;
        const std::function<void(int)> &body;
        std::atomic<int> next{0};
        std::atomic<bool> failed{false};
        std::mutex errorMutex;
        std::exception_ptr error;
    };

    static void execute(Job &job) noexcept {
        try {
            while (!job.failed.load(std::memory_order_relaxed)) {
                const int row = job.next.fetch_add(1, std::memory_order_relaxed);
                if (row >= job.count) break;
                job.body(row);
            }
        } catch (...) {
            std::lock_guard lock(job.errorMutex);
            if (!job.error) job.error = std::current_exception();
            job.failed.store(true, std::memory_order_relaxed);
        }
    }

    void workerLoop(std::size_t seen) {
        std::unique_lock state(stateMutex_);
        for (;;) {
            ready_.wait(state, [&] { return stopping_ || generation_ != seen; });
            if (stopping_) return;
            seen = generation_;
            Job *job = active_;
            state.unlock();
            execute(*job);
            state.lock();
            if (--remaining_ == 0) done_.notify_one();
        }
    }

    const unsigned limit_;
    std::mutex ownerMutex_, stateMutex_;
    std::condition_variable ready_, done_;
    std::vector<std::thread> workers_;
    Job *active_ = nullptr;
    std::size_t generation_ = 0, remaining_ = 0;
    bool stopping_ = false;
};

} // namespace oma::core::transform::detail
