#pragma once
// caramel/octane/config.hpp — Default Octane configuration
//
// Published to user's config/octane.hpp on `caramel install octane`.
// Users edit the published copy; this header provides the defaults.

#include <cstddef>
#include <string>

namespace caramel::octane {

struct OctaneConfig {
    // Number of worker threads (default: hardware concurrency)
    std::size_t workers          = 4;

    // Max concurrent requests per worker slot
    std::size_t max_concurrent   = 256;

    // Max requests a worker handles before recycling (0 = unlimited)
    std::size_t max_requests     = 0;

    // Server listen host
    std::string host             = "0.0.0.0";

    // Server listen port
    std::uint16_t port           = 8000;

    // Task worker threads for concurrent background tasks
    std::size_t task_workers     = 2;

    // Warm the cache_table on boot
    bool warm_on_boot            = true;

    // Flush the state on each request (Laravel Octane default: true)
    bool flush_state             = true;
};

inline OctaneConfig default_config() {
    return OctaneConfig{};
}

} // namespace caramel::octane
