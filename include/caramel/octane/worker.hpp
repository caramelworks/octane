#pragma once
// caramel/octane/worker.hpp — Persistent Octane worker process
//
// OctaneWorker keeps the application bootstrapped in memory across requests.
// It owns a TaskWorker (background tasks), TickManager (intervals), and a
// CacheTable (shared state). The app handler is bootstrapped once and reused.
//
// In production you'd layer this behind a socket listener (Swoole, RoadRunner,
// or a plain POSIX accept-loop). Here we model the lifecycle and dispatch path.
//
// Usage:
//   OctaneWorker worker(config);
//   worker.set_handler([](const RawRequest& req) -> RawResponse { ... });
//   worker.boot();
//   auto resp = worker.handle(req);   // called per request
//   worker.shutdown();

#include <caramel/octane/cache_table.hpp>
#include <caramel/octane/config.hpp>
#include <caramel/octane/request_handler.hpp>
#include <caramel/octane/task_worker.hpp>
#include <caramel/octane/tick_manager.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

namespace caramel::octane {

// ---------------------------------------------------------------------------
// WorkerState — lifecycle state machine
// ---------------------------------------------------------------------------
enum class WorkerState {
    Idle,       // created, not yet booted
    Running,    // handling requests
    Draining,   // shutting down — no new requests accepted
    Stopped,    // fully stopped
};

// ---------------------------------------------------------------------------
// OctaneWorker — the persistent server worker
// ---------------------------------------------------------------------------
class OctaneWorker {
public:
    explicit OctaneWorker(OctaneConfig cfg = {})
        : config_(cfg),
          task_worker_(cfg.task_workers),
          tracing_handler_(std::make_unique<TracingRequestHandler>(make_default_handler())) {}

    ~OctaneWorker() {
        if (state_ != WorkerState::Stopped)
            shutdown();
    }

    OctaneWorker(const OctaneWorker&) = delete;
    OctaneWorker& operator=(const OctaneWorker&) = delete;

    // -----------------------------------------------------------------------
    // Configuration
    // -----------------------------------------------------------------------
    const OctaneConfig& config() const { return config_; }

    // Set the application request handler (must be called before boot())
    void set_handler(HandlerFn fn) {
        tracing_handler_ = std::make_unique<TracingRequestHandler>(std::move(fn));
    }

    // Register a tick callback (must be called before boot())
    template <typename Duration>
    void tick(const std::string& name, Duration interval, std::function<void()> cb) {
        tick_manager_.add(name, interval, std::move(cb));
    }

    // -----------------------------------------------------------------------
    // Lifecycle
    // -----------------------------------------------------------------------

    // Boot: start background services, warm cache, begin accepting requests
    void boot() {
        if (state_ != WorkerState::Idle)
            throw std::runtime_error("OctaneWorker::boot() called in non-Idle state");

        if (config_.warm_on_boot) {
            // Warm the in-process cache table (no-op here; hook for subclasses)
            on_warm();
        }

        tick_manager_.start();
        state_ = WorkerState::Running;
        ++boots_;
    }

    // Handle a single request (called by the accept loop / test harness)
    RawResponse handle(const RawRequest& req) {
        if (state_ != WorkerState::Running)
            return service_unavailable();

        ++requests_handled_;

        if (!tracing_handler_) {
            RawResponse r;
            r.status_code = 404;
            r.body = "No handler registered";
            return r;
        }

        auto resp = tracing_handler_->handle(req);

        if (config_.flush_state) {
            // Flush per-request state (Octane flushes service container bindings)
            on_flush();
        }

        // Max requests recycling
        if (config_.max_requests > 0 &&
            requests_handled_.load() >= config_.max_requests) {
            on_max_requests_reached();
        }

        return resp;
    }

    // Graceful shutdown
    void shutdown() {
        state_ = WorkerState::Draining;
        tick_manager_.stop();
        task_worker_.shutdown();
        state_ = WorkerState::Stopped;
    }

    // -----------------------------------------------------------------------
    // Accessors
    // -----------------------------------------------------------------------
    WorkerState       state()            const { return state_; }
    std::uint64_t     requests_handled() const { return requests_handled_.load(); }
    std::uint64_t     boots()            const { return boots_.load(); }
    TaskWorker&       tasks()                  { return task_worker_; }
    TickManager&      ticks()                  { return tick_manager_; }
    CacheTable&       table()                  { return CacheTable::instance(); }

    const TracingRequestHandler* handler_stats() const {
        return tracing_handler_.get();
    }

protected:
    // Hooks for subclasses
    virtual void on_warm()  {}
    virtual void on_flush() {}
    virtual void on_max_requests_reached() {
        // In production: schedule graceful restart of this worker process.
        // Here we just reset the counter so the worker keeps running.
        requests_handled_.store(0);
    }

private:
    static HandlerFn make_default_handler() {
        return [](const RawRequest&) -> RawResponse {
            RawResponse r;
            r.status_code = 200;
            r.body = "Caramel Octane";
            r.set_header("Content-Type", "text/plain");
            return r;
        };
    }

    static RawResponse service_unavailable() {
        RawResponse r;
        r.status_code = 503;
        r.body = "Worker unavailable";
        r.set_header("Content-Type", "text/plain");
        return r;
    }

    OctaneConfig config_;
    TaskWorker task_worker_;
    TickManager tick_manager_;
    std::unique_ptr<TracingRequestHandler> tracing_handler_;
    std::atomic<WorkerState> state_{WorkerState::Idle};
    std::atomic<std::uint64_t> requests_handled_{0};
    std::atomic<std::uint64_t> boots_{0};
};

} // namespace caramel::octane
