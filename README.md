# Caramel Octane

High-performance persistent application server for the Caramel C++ framework — a C++ port of Laravel Octane.

Octane keeps the application bootstrapped in memory across requests, eliminating per-request boot overhead and enabling shared in-process state.

## Install

```bash
caramel install octane
```

## Quickstart

```cpp
#include <caramel/octane/octane.hpp>
using namespace caramel::octane;

// Configure
OctaneConfig cfg;
cfg.workers     = 8;
cfg.port        = 8000;
cfg.max_requests = 1000;   // recycle worker after 1000 requests (0 = never)

// Create a persistent worker
OctaneWorker worker(cfg);

// Set the application handler (bootstrapped once)
worker.set_handler([](const RawRequest& req) -> RawResponse {
    RawResponse resp;
    resp.status_code = 200;
    resp.body = "Hello from " + req.path;
    resp.set_header("Content-Type", "text/plain");
    return resp;
});

// Register periodic ticks
worker.tick("metrics", std::chrono::seconds(60), [] {
    // report metrics every 60 seconds
});

// Boot (starts background threads)
worker.boot();

// Dispatch background tasks from any handler
worker.tasks().dispatch([] { /* background work */ });

// Use the shared in-memory cache table (survives across requests)
auto& table = worker.table();
table.set("hit_count", "0");
table.increment("hit_count");

// Shutdown gracefully (blocks until all in-flight requests complete)
worker.shutdown();
```

## Service Provider

Installed automatically via `caramel install octane`:

```cpp
// bootstrap/providers.cpp (auto-managed)
#include <caramel/octane/service_provider.hpp>
app.provider<caramel::octane::OctaneServiceProvider>();
```

## Configuration

After install, edit `config/octane.hpp`:

```cpp
#include <caramel/octane/config.hpp>
inline caramel::octane::OctaneConfig configure_octane() {
    caramel::octane::OctaneConfig cfg;
    cfg.workers      = 8;
    cfg.port         = 8000;
    cfg.task_workers = 4;
    cfg.max_requests = 500;
    cfg.flush_state  = true;
    return cfg;
}
```

## Components

| Component | Description |
|-----------|-------------|
| `OctaneWorker` | Persistent request-handling worker with lifecycle management |
| `CacheTable` | Thread-safe shared in-memory key-value store (survives requests) |
| `TaskWorker` | Thread pool for concurrent background task dispatch |
| `TickManager` | Periodic callback scheduler (intervals/heartbeats) |
| `TracingRequestHandler` | Request handler wrapper with timing + error tracking stats |
| `OctaneServiceProvider` | Auto-registered service provider |

## Artisan Commands

```bash
caramel octane:start    # Start the Octane server
caramel octane:stop     # Gracefully stop the server
caramel octane:status   # Show worker status and stats
```
