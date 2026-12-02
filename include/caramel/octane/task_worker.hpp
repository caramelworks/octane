#pragma once
// caramel/octane/task_worker.hpp — Concurrent task execution pool
//
// A thread pool for executing background tasks concurrently. Octane uses this
// for concurrent tasks dispatched during request handling.
//
// Usage:
//   TaskWorker pool(4);
//   pool.dispatch([]{ /* background work */ });
//   pool.dispatch_after(std::chrono::seconds(2), []{ /* delayed */ });
//   pool.shutdown();  // wait for all tasks

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <vector>

namespace caramel::octane {

class TaskWorker {
public:
    struct Task {
        std::function<void()> fn;
        std::chrono::steady_clock::time_point run_at;
    };

    explicit TaskWorker(std::size_t thread_count = 2) {
        for (std::size_t i = 0; i < thread_count; ++i) {
            threads_.emplace_back([this] { worker_loop(); });
        }
    }

    ~TaskWorker() { shutdown(); }

    TaskWorker(const TaskWorker&) = delete;
    TaskWorker& operator=(const TaskWorker&) = delete;

    // Dispatch a task immediately
    void dispatch(std::function<void()> fn) {
        enqueue(std::move(fn), std::chrono::steady_clock::now());
    }

    // Dispatch with a delay
    template <typename Duration>
    void dispatch_after(Duration delay, std::function<void()> fn) {
        enqueue(std::move(fn), std::chrono::steady_clock::now() +
                std::chrono::duration_cast<std::chrono::milliseconds>(delay));
    }

    // Dispatch and get a future for the result
    template <typename F, typename R = std::invoke_result_t<F>>
    std::future<R> dispatch_future(F&& fn) {
        auto promise = std::make_shared<std::promise<R>>();
        auto future  = promise->get_future();
        dispatch([p = promise, f = std::forward<F>(fn)]() mutable {
            try {
                if constexpr (std::is_void_v<R>) {
                    f();
                    p->set_value();
                } else {
                    p->set_value(f());
                }
            } catch (...) {
                p->set_exception(std::current_exception());
            }
        });
        return future;
    }

    // Graceful shutdown: stop accepting tasks, drain pending ones
    void shutdown() {
        {
            std::lock_guard lock(mu_);
            if (stopped_) return;
            stopped_ = true;
        }
        cv_.notify_all();
        for (auto& t : threads_) {
            if (t.joinable()) t.join();
        }
    }

    // Number of pending tasks (approximate)
    std::size_t pending() const {
        std::lock_guard lock(mu_);
        return queue_.size();
    }

    std::size_t thread_count() const { return threads_.size(); }

private:
    struct PriorityTask {
        std::chrono::steady_clock::time_point run_at;
        std::function<void()> fn;

        bool operator>(const PriorityTask& o) const { return run_at > o.run_at; }
    };

    void enqueue(std::function<void()> fn,
                 std::chrono::steady_clock::time_point run_at) {
        {
            std::lock_guard lock(mu_);
            if (stopped_)
                throw std::runtime_error("TaskWorker: dispatch after shutdown");
            queue_.push(PriorityTask{run_at, std::move(fn)});
        }
        cv_.notify_one();
    }

    void worker_loop() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock lock(mu_);

                // Phase 1: wait until there is at least one task (or stop signal)
                cv_.wait(lock, [this] { return stopped_ || !queue_.empty(); });
                if (stopped_ && queue_.empty()) return;
                if (queue_.empty()) continue;

                // Phase 2: if the nearest task isn't ready, sleep until it is.
                // Use wait_until so a newly enqueued earlier task can interrupt us.
                auto run_at = queue_.top().run_at;
                if (run_at > std::chrono::steady_clock::now()) {
                    cv_.wait_until(lock, run_at);
                    // Re-loop: re-check stop + re-evaluate which task is next.
                    continue;
                }

                // Phase 3: pop and run
                auto top = queue_.top();
                queue_.pop();
                task = std::move(top.fn);
            }
            try { task(); } catch (...) {}
        }
    }

    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool stopped_ = false;
    std::priority_queue<PriorityTask,
                        std::vector<PriorityTask>,
                        std::greater<PriorityTask>> queue_;
    std::vector<std::thread> threads_;
};

} // namespace caramel::octane
