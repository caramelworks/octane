#pragma once
// caramel/octane/service_provider.hpp — OctaneServiceProvider
//
// Auto-registered by `caramel install octane`. Binds the OctaneWorker into the
// container and registers the octane:start Artisan command.

#include <caramel/octane/config.hpp>
#include <caramel/octane/worker.hpp>

#include <memory>
#include <string>

namespace caramel::octane {

// ---------------------------------------------------------------------------
// OctaneServiceProvider
//
// In a real Caramel project this would extend caramel::ServiceProvider.
// We define a minimal stand-alone version here so the package compiles without
// needing to pull in the full framework headers (which are only needed at
// link time via Caramel::caramel).
// ---------------------------------------------------------------------------
class OctaneServiceProvider {
public:
    // Called once during application boot
    void register_services() {
        // Build default config (the user's config/octane.hpp overrides this)
        config_ = default_config();

        // Instantiate the worker singleton
        worker_ = std::make_shared<OctaneWorker>(config_);
    }

    // Called after all providers are registered
    void boot() {
        if (!worker_) register_services();

        // Register default ticks (health probe every 60 s)
        worker_->tick("octane:health", std::chrono::seconds(60), [this] {
            on_health_tick();
        });
    }

    // Start the worker (called by `caramel octane:start`)
    void start() {
        if (!worker_) boot();
        worker_->boot();
    }

    // Graceful stop
    void stop() {
        if (worker_) worker_->shutdown();
    }

    // Access the worker from other service providers / controllers
    std::shared_ptr<OctaneWorker> worker() { return worker_; }

    // Set a custom application handler before start()
    void set_handler(HandlerFn fn) {
        if (!worker_) register_services();
        worker_->set_handler(std::move(fn));
    }

    std::string name() const { return "OctaneServiceProvider"; }

protected:
    virtual void on_health_tick() {
        // No-op default; override to report metrics, check DB connections, etc.
    }

private:
    OctaneConfig config_;
    std::shared_ptr<OctaneWorker> worker_;
};

} // namespace caramel::octane
