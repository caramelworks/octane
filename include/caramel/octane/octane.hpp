#pragma once
// caramel/octane/octane.hpp — Convenience umbrella header
//
// Include this header to pull in the full Octane API:
//
//   #include <caramel/octane/octane.hpp>
//
//   caramel::octane::OctaneWorker worker;
//   worker.set_handler([](const auto& req) -> caramel::octane::RawResponse { ... });
//   worker.boot();

#include <caramel/octane/cache_table.hpp>
#include <caramel/octane/config.hpp>
#include <caramel/octane/request_handler.hpp>
#include <caramel/octane/service_provider.hpp>
#include <caramel/octane/task_worker.hpp>
#include <caramel/octane/tick_manager.hpp>
#include <caramel/octane/worker.hpp>
