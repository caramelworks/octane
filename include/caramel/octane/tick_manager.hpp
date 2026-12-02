#pragma once
// caramel/octane/tick_manager.hpp — Periodic callback scheduler
//
// Registers named callbacks that fire at a given interval in a background
// thread. Equivalent to Octane's tick system.
//
// Usage:
//   TickManager ticks;
//   ticks.add("heartbeat", std::chrono::seconds(5), []{ /* ... */ });
//   ticks.start();
//   // ...
//   ticks.stop();

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace caramel::octane {

struct TickEntry {
    std::string name;
    std::chrono::milliseconds interval;
    std::function<void()> callback;
    std::chrono::steady_clock::time_point next_fire;
};

class TickManager {
public:
    TickManager() = default;
    ~TickManager() { stop(); }

    TickManager(const TickManager&) = delete;
    TickManager& operator=(const TickManager&) = delete;

    // Register a tick callback
    template <typename Duration>
    void add(const std::string& name, Duration interval, std::function<void()> cb) {
        std::lock_guard lock(mu_);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(interval);
        ticks_.push_back(TickEntry{
            name,
            ms,
            std::move(cb),
            std::chrono::steady_clock::now() + ms
        });
    }

    // Remove a tick by name
    void remove(const std::string& name) {
        std::lock_guard lock(mu_);
        ticks_.erase(
            std::remove_if(ticks_.begin(), ticks_.end(),
                           [&](const TickEntry& e){ return e.name == name; }),
            ticks_.end());
    }

    // Start background scheduler thread
    void start() {
        if (running_.exchange(true)) return; // already running
        thread_ = std::thread([this] { run(); });
    }

    // Stop background scheduler thread (blocks until stopped)
    void stop() {
        if (!running_.exchange(false)) return;
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    bool is_running() const { return running_.load(); }
    std::size_t tick_count() const {
        std::lock_guard lock(mu_);
        return ticks_.size();
    }

private:
    void run() {
        while (running_.load()) {
            auto now = std::chrono::steady_clock::now();
            std::chrono::steady_clock::time_point next_wake =
                now + std::chrono::seconds(1);

            {
                std::lock_guard lock(mu_);
                for (auto& tick : ticks_) {
                    if (now >= tick.next_fire) {
                        try { tick.callback(); } catch (...) {}
                        tick.next_fire = now + tick.interval;
                    }
                    if (tick.next_fire < next_wake)
                        next_wake = tick.next_fire;
                }
            }

            // Sleep until next event or stop signal
            std::unique_lock wait_lock(wait_mu_);
            cv_.wait_until(wait_lock, next_wake,
                           [this] { return !running_.load(); });
        }
    }

    mutable std::mutex mu_;
    std::mutex wait_mu_;
    std::condition_variable cv_;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::vector<TickEntry> ticks_;
};

} // namespace caramel::octane
