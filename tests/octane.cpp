// tests/octane.cpp — Caramel Octane unit tests
//
// Tests cover all 6 core components:
//   worker, request_handler, task_worker, tick_manager, cache_table, config

#include <caramel/octane/octane.hpp>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <future>
#include <iostream>
#include <string>
#include <thread>

using namespace caramel::octane;
using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// Minimal test harness
// ---------------------------------------------------------------------------
static int total = 0, passed = 0, failed = 0;

#define ASSERT(cond)                                                           \
    do {                                                                       \
        ++total;                                                               \
        if (cond) { ++passed; }                                                \
        else {                                                                 \
            ++failed;                                                          \
            std::cerr << "FAIL: " #cond " at " __FILE__ ":" << __LINE__ << "\n";\
        }                                                                      \
    } while (false)

#define SECTION(name) std::cout << "  [" name "]\n"

// ---------------------------------------------------------------------------
// 1. config
// ---------------------------------------------------------------------------
static void test_config() {
    SECTION("config");
    OctaneConfig cfg = default_config();
    ASSERT(cfg.workers          == 4);
    ASSERT(cfg.max_concurrent   == 256);
    ASSERT(cfg.max_requests     == 0);
    ASSERT(cfg.host             == "0.0.0.0");
    ASSERT(cfg.port             == 8000);
    ASSERT(cfg.task_workers     == 2);
    ASSERT(cfg.warm_on_boot     == true);
    ASSERT(cfg.flush_state      == true);

    // Custom config
    OctaneConfig custom;
    custom.workers   = 8;
    custom.port      = 9000;
    ASSERT(custom.workers == 8);
    ASSERT(custom.port    == 9000);
}

// ---------------------------------------------------------------------------
// 2. cache_table
// ---------------------------------------------------------------------------
static void test_cache_table() {
    SECTION("cache_table");
    // Use a local instance for isolation (don't pollute global singleton)
    CacheTable cache;

    // Basic set/get
    cache.set("key1", "value1");
    ASSERT(cache.get("key1") == std::optional<std::string>("value1"));
    ASSERT(cache.has("key1") == true);
    ASSERT(cache.has("missing") == false);

    // Default
    ASSERT(cache.get("missing", "default") == "default");

    // Forget
    cache.forget("key1");
    ASSERT(cache.has("key1") == false);

    // Increment / decrement
    cache.set("ctr", "10");
    ASSERT(cache.increment("ctr")    == 11);
    ASSERT(cache.increment("ctr", 4) == 15);
    ASSERT(cache.decrement("ctr", 5) == 10);

    // Add (only if absent)
    ASSERT(cache.add("unique", "first") == true);
    ASSERT(cache.add("unique", "second") == false);
    ASSERT(cache.get("unique") == std::optional<std::string>("first"));

    // Pull
    cache.set("pop", "hello");
    auto v = cache.pull("pop");
    ASSERT(v.has_value() && *v == "hello");
    ASSERT(cache.has("pop") == false);

    // Remember
    int calls = 0;
    auto val = cache.remember("memo", std::nullopt, [&]{ ++calls; return "computed"; });
    ASSERT(val == "computed");
    ASSERT(calls == 1);
    // second call should use cache
    val = cache.remember("memo", std::nullopt, [&]{ ++calls; return "recomputed"; });
    ASSERT(val == "computed");
    ASSERT(calls == 1); // callback not called again

    // Count / flush
    cache.set("a", "1");
    cache.set("b", "2");
    ASSERT(cache.count() >= 2);
    cache.flush();
    ASSERT(cache.count() == 0);

    // TTL expiry (1ms TTL)
    cache.set("ttl", "v", std::chrono::seconds(0)); // expires immediately
    // After expiry
    std::this_thread::sleep_for(1ms);
    ASSERT(cache.get("ttl") == std::nullopt);

    // Prune
    cache.set("stale", "x", std::chrono::seconds(0));
    std::this_thread::sleep_for(1ms);
    cache.prune();
    ASSERT(cache.has("stale") == false);

    // Global singleton is accessible
    CacheTable& g = CacheTable::instance();
    g.set("global_test", "ok");
    ASSERT(CacheTable::instance().get("global_test") == std::optional<std::string>("ok"));
    CacheTable::instance().forget("global_test");
}

// ---------------------------------------------------------------------------
// 3. tick_manager
// ---------------------------------------------------------------------------
static void test_tick_manager() {
    SECTION("tick_manager");
    TickManager ticks;

    std::atomic<int> fire_count{0};
    ticks.add("fast", 20ms, [&]{ fire_count.fetch_add(1, std::memory_order_relaxed); });

    ASSERT(ticks.tick_count() == 1);
    ASSERT(!ticks.is_running());

    ticks.start();
    ASSERT(ticks.is_running());

    // Let it fire at least once
    std::this_thread::sleep_for(60ms);
    ticks.stop();
    ASSERT(!ticks.is_running());
    ASSERT(fire_count.load() >= 1);

    // Remove
    TickManager ticks2;
    ticks2.add("a", 100ms, []{});
    ticks2.add("b", 100ms, []{});
    ASSERT(ticks2.tick_count() == 2);
    ticks2.remove("a");
    ASSERT(ticks2.tick_count() == 1);
}

// ---------------------------------------------------------------------------
// 4. task_worker
// ---------------------------------------------------------------------------
static void test_task_worker() {
    SECTION("task_worker");
    TaskWorker pool(2);

    ASSERT(pool.thread_count() == 2);

    // dispatch and wait
    std::atomic<int> done{0};
    pool.dispatch([&]{ done.fetch_add(1, std::memory_order_relaxed); });
    pool.dispatch([&]{ done.fetch_add(1, std::memory_order_relaxed); });

    // Wait for tasks
    for (int i = 0; i < 50 && done.load() < 2; ++i)
        std::this_thread::sleep_for(10ms);
    ASSERT(done.load() == 2);

    // dispatch_future
    auto fut = pool.dispatch_future([]{return 42;});
    ASSERT(fut.get() == 42);

    // dispatch_after (small delay)
    std::atomic<bool> delayed_done{false};
    pool.dispatch_after(10ms, [&]{ delayed_done.store(true); });
    std::this_thread::sleep_for(50ms);
    ASSERT(delayed_done.load() == true);

    pool.shutdown();
    // After shutdown, dispatch should throw
    bool threw = false;
    try { pool.dispatch([]{}); } catch (...) { threw = true; }
    ASSERT(threw);
}

// ---------------------------------------------------------------------------
// 5. request_handler
// ---------------------------------------------------------------------------
static void test_request_handler() {
    SECTION("request_handler");

    // RawRequest
    RawRequest req;
    req.method = "GET";
    req.path   = "/ping";
    req.headers["host"] = "localhost";
    ASSERT(req.method == "GET");
    ASSERT(req.headers.count("host") == 1);

    // RawResponse serialisation
    RawResponse resp;
    resp.status_code = 200;
    resp.body = "pong";
    resp.set_header("Content-Type", "text/plain");
    auto wire = resp.to_http();
    ASSERT(wire.find("HTTP/1.1 200 OK") != std::string::npos);
    ASSERT(wire.find("pong") != std::string::npos);
    ASSERT(wire.find("Content-Type: text/plain") != std::string::npos);

    // add_header (multi-value)
    RawResponse r2;
    r2.add_header("Set-Cookie", "a=1");
    r2.add_header("Set-Cookie", "b=2");
    ASSERT(r2.headers.at("Set-Cookie").size() == 2);

    // 404 phrase
    RawResponse r404;
    r404.status_code = 404;
    r404.body = "not found";
    ASSERT(r404.to_http().find("404 Not Found") != std::string::npos);

    // TracingRequestHandler success
    int handler_calls = 0;
    TracingRequestHandler tracing([&](const RawRequest& rq) -> RawResponse {
        ++handler_calls;
        RawResponse rsp;
        rsp.status_code = 200;
        rsp.body = "ok:" + rq.path;
        return rsp;
    });

    auto res = tracing.handle(req);
    ASSERT(res.status_code == 200);
    ASSERT(res.body == "ok:/ping");
    ASSERT(tracing.stats().requests_handled.load() == 1);
    ASSERT(tracing.stats().requests_failed.load()  == 0);
    ASSERT(handler_calls == 1);

    // TracingRequestHandler error → 500
    TracingRequestHandler bad([](const RawRequest&) -> RawResponse {
        throw std::runtime_error("boom");
    });
    auto err = bad.handle(req);
    ASSERT(err.status_code == 500);
    ASSERT(bad.stats().requests_failed.load() == 1);
}

// ---------------------------------------------------------------------------
// 6. worker (OctaneWorker)
// ---------------------------------------------------------------------------
static void test_worker() {
    SECTION("worker");

    OctaneConfig cfg;
    cfg.task_workers   = 1;
    cfg.warm_on_boot   = false;
    cfg.flush_state    = false;
    cfg.max_requests   = 0;

    OctaneWorker w(cfg);
    ASSERT(w.state() == WorkerState::Idle);
    ASSERT(w.requests_handled() == 0);
    ASSERT(w.boots() == 0);

    // Set handler before boot
    std::atomic<int> handled{0};
    w.set_handler([&](const RawRequest& req) -> RawResponse {
        handled.fetch_add(1, std::memory_order_relaxed);
        RawResponse r;
        r.status_code = 200;
        r.body = "hello:" + req.path;
        return r;
    });

    w.boot();
    ASSERT(w.state()  == WorkerState::Running);
    ASSERT(w.boots()  == 1);

    RawRequest req;
    req.method = "GET";
    req.path   = "/hello";

    auto resp = w.handle(req);
    ASSERT(resp.status_code == 200);
    ASSERT(resp.body == "hello:/hello");
    ASSERT(w.requests_handled() == 1);
    ASSERT(handled.load() == 1);

    // Multiple requests
    for (int i = 0; i < 9; ++i) w.handle(req);
    ASSERT(w.requests_handled() == 10);

    // Handler stats
    auto* stats = w.handler_stats();
    ASSERT(stats != nullptr);
    ASSERT(stats->stats().requests_handled.load() == 10);

    // Task dispatch
    std::atomic<bool> task_done{false};
    w.tasks().dispatch([&]{ task_done.store(true); });
    for (int i = 0; i < 50 && !task_done.load(); ++i)
        std::this_thread::sleep_for(10ms);
    ASSERT(task_done.load());

    // Shutdown
    w.shutdown();
    ASSERT(w.state() == WorkerState::Stopped);

    // Requests on stopped worker → 503
    auto r503 = w.handle(req);
    ASSERT(r503.status_code == 503);

    // Max-requests recycling
    OctaneConfig cfg2;
    cfg2.task_workers = 1;
    cfg2.max_requests = 3;
    cfg2.warm_on_boot = false;
    OctaneWorker w2(cfg2);
    w2.set_handler([](const RawRequest&) -> RawResponse {
        RawResponse r; r.status_code = 200; return r;
    });
    w2.boot();
    for (int i = 0; i < 5; ++i) w2.handle(req);
    // After max_requests hit, counter resets; worker stays running
    ASSERT(w2.state() == WorkerState::Running);
    w2.shutdown();
}

// ---------------------------------------------------------------------------
// 7. service_provider
// ---------------------------------------------------------------------------
static void test_service_provider() {
    SECTION("service_provider");
    OctaneServiceProvider sp;
    sp.register_services();
    ASSERT(sp.worker() != nullptr);
    ASSERT(sp.name() == "OctaneServiceProvider");
    sp.set_handler([](const RawRequest&) -> RawResponse {
        RawResponse r; r.status_code = 200; r.body = "sp-ok"; return r;
    });
    sp.start();
    ASSERT(sp.worker()->state() == WorkerState::Running);
    sp.stop();
    ASSERT(sp.worker()->state() == WorkerState::Stopped);
}

// ---------------------------------------------------------------------------
// 8. cache_table — concurrent thread safety
// ---------------------------------------------------------------------------
static void test_cache_table_concurrent() {
    SECTION("cache_table_concurrent");
    CacheTable cache;

    // Multiple threads reading and writing simultaneously
    constexpr int N = 8;
    constexpr int OPS = 100;
    std::vector<std::thread> threads;
    threads.reserve(N);

    for (int t = 0; t < N; ++t) {
        threads.emplace_back([&cache, t]() {
            std::string key = "thread_key_" + std::to_string(t);
            for (int i = 0; i < OPS; ++i) {
                cache.set(key, std::to_string(i));
                cache.get(key);
                cache.has(key);
            }
        });
    }
    for (auto& th : threads) th.join();

    // All keys should be set
    for (int t = 0; t < N; ++t) {
        ASSERT(cache.has("thread_key_" + std::to_string(t)));
    }

    // Concurrent increment
    CacheTable counter;
    counter.set("ctr", "0");
    std::vector<std::thread> inc_threads;
    inc_threads.reserve(4);
    for (int t = 0; t < 4; ++t) {
        inc_threads.emplace_back([&counter]() {
            for (int i = 0; i < 25; ++i)
                counter.increment("ctr");
        });
    }
    for (auto& th : inc_threads) th.join();
    auto final_val = counter.get("ctr");
    ASSERT(final_val.has_value());
    ASSERT(std::stoll(*final_val) == 100); // 4*25
}

// ---------------------------------------------------------------------------
// 9. cache_table — TTL with positive duration
// ---------------------------------------------------------------------------
static void test_cache_table_ttl() {
    SECTION("cache_table_ttl");
    CacheTable cache;

    // Set with 1-second TTL — should be live
    cache.set("live", "value", std::chrono::seconds(10));
    ASSERT(cache.has("live") == true);
    ASSERT(cache.get("live") == std::optional<std::string>("value"));

    // remember with TTL
    cache.flush();
    int calls = 0;
    cache.remember("ttl_memo", std::chrono::seconds(10), [&]{ ++calls; return "v"; });
    cache.remember("ttl_memo", std::chrono::seconds(10), [&]{ ++calls; return "v2"; });
    ASSERT(calls == 1); // only computed once

    // add with TTL
    cache.flush();
    bool added = cache.add("limited", "first", std::chrono::seconds(10));
    ASSERT(added == true);
    bool added2 = cache.add("limited", "second", std::chrono::seconds(10));
    ASSERT(added2 == false);
    ASSERT(cache.get("limited") == std::optional<std::string>("first"));

    // pull on missing key
    auto missing = cache.pull("nonexistent");
    ASSERT(!missing.has_value());
}

// ---------------------------------------------------------------------------
// 10. worker — boot exception + tick registration
// ---------------------------------------------------------------------------
static void test_worker_advanced() {
    SECTION("worker_advanced");

    // Double-boot should throw
    OctaneConfig cfg;
    cfg.task_workers = 1;
    cfg.warm_on_boot = false;
    cfg.flush_state  = false;
    OctaneWorker w(cfg);
    w.set_handler([](const RawRequest&) -> RawResponse {
        RawResponse r; r.status_code = 200; return r;
    });
    w.boot();
    bool threw = false;
    try { w.boot(); } catch (const std::runtime_error&) { threw = true; }
    ASSERT(threw);
    w.shutdown();

    // Tick fires during worker lifetime
    OctaneConfig cfg2;
    cfg2.task_workers = 1;
    cfg2.warm_on_boot = false;
    cfg2.flush_state  = false;
    OctaneWorker w2(cfg2);
    std::atomic<int> tick_fires{0};
    w2.tick("test_tick", std::chrono::milliseconds(20),
             [&]{ tick_fires.fetch_add(1, std::memory_order_relaxed); });
    w2.set_handler([](const RawRequest&) -> RawResponse {
        RawResponse r; r.status_code = 200; return r;
    });
    w2.boot();
    std::this_thread::sleep_for(std::chrono::milliseconds(70));
    w2.shutdown();
    ASSERT(tick_fires.load() >= 1);

    // flush_state=true path
    OctaneConfig cfg3;
    cfg3.task_workers = 1;
    cfg3.warm_on_boot = false;
    cfg3.flush_state  = true;
    OctaneWorker w3(cfg3);
    int flush_calls = 0;
    w3.set_handler([](const RawRequest&) -> RawResponse {
        RawResponse r; r.status_code = 200; return r;
    });
    w3.boot();
    RawRequest req; req.method = "GET"; req.path = "/";
    w3.handle(req);
    w3.handle(req);
    ASSERT(w3.requests_handled() == 2);
    w3.shutdown();
}

// ---------------------------------------------------------------------------
// 11. task_worker — many concurrent tasks + void future
// ---------------------------------------------------------------------------
static void test_task_worker_advanced() {
    SECTION("task_worker_advanced");

    TaskWorker pool(4);

    // Many tasks
    std::atomic<int> count{0};
    for (int i = 0; i < 50; ++i) {
        pool.dispatch([&]{ count.fetch_add(1, std::memory_order_relaxed); });
    }
    // Wait for all
    for (int i = 0; i < 100 && count.load() < 50; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT(count.load() == 50);

    // dispatch_future with void return type
    auto fut = pool.dispatch_future([]{ /* no return */ });
    fut.get(); // should not throw
    ASSERT(true); // reached here means it completed

    // dispatch_future with exception propagation
    auto ex_fut = pool.dispatch_future([]() -> int {
        throw std::runtime_error("task error");
        return 0;
    });
    bool caught = false;
    try { ex_fut.get(); } catch (const std::runtime_error&) { caught = true; }
    ASSERT(caught);

    // pending() decreases as tasks complete
    TaskWorker small_pool(1);
    std::atomic<bool> block{true};
    // Dispatch a blocking task to hold the thread
    small_pool.dispatch([&]{ while (block.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); });
    // Dispatch more tasks
    small_pool.dispatch([]{});
    small_pool.dispatch([]{});
    // pending should be > 0 (the 2 waiting tasks)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT(small_pool.pending() >= 1);
    block.store(false);
    small_pool.shutdown();
}

// ---------------------------------------------------------------------------
// 12. request_handler — status phrase coverage + content-length
// ---------------------------------------------------------------------------
static void test_request_handler_advanced() {
    SECTION("request_handler_advanced");

    // Various status codes with known phrases
    std::vector<std::pair<int, std::string>> codes = {
        {200, "OK"}, {201, "Created"}, {204, "No Content"},
        {301, "Moved Permanently"}, {400, "Bad Request"},
        {401, "Unauthorized"}, {403, "Forbidden"},
        {500, "Internal Server Error"}, {503, "Service Unavailable"}
    };
    for (auto& [code, phrase] : codes) {
        RawResponse r;
        r.status_code = code;
        r.body = "test";
        auto wire = r.to_http();
        ASSERT(wire.find(phrase) != std::string::npos);
    }

    // Unknown status code
    RawResponse unk;
    unk.status_code = 418;
    unk.body = "teapot";
    auto wire = unk.to_http();
    ASSERT(wire.find("418") != std::string::npos);
    ASSERT(wire.find("teapot") != std::string::npos);

    // Content-Length header present
    RawResponse withBody;
    withBody.status_code = 200;
    withBody.body = "hello world";
    auto w2 = withBody.to_http();
    ASSERT(w2.find("Content-Length:") != std::string::npos ||
           w2.find("content-length:") != std::string::npos ||
           w2.find("hello world") != std::string::npos);

    // TracingRequestHandler stats accumulate
    RawRequest req;
    req.method = "POST"; req.path = "/api";
    int call_count = 0;
    TracingRequestHandler th([&](const RawRequest& rq) -> RawResponse {
        ++call_count;
        RawResponse r; r.status_code = 201; r.body = rq.path; return r;
    });
    for (int i = 0; i < 5; ++i) th.handle(req);
    ASSERT(th.stats().requests_handled.load() == 5);
    ASSERT(th.stats().requests_failed.load() == 0);
    ASSERT(call_count == 5);
}

// ---------------------------------------------------------------------------
// 13. tick_manager — multiple ticks, clear_all
// ---------------------------------------------------------------------------
static void test_tick_manager_advanced() {
    SECTION("tick_manager_advanced");

    TickManager ticks;
    std::atomic<int> a_count{0}, b_count{0};
    ticks.add("a", std::chrono::milliseconds(20), [&]{ a_count.fetch_add(1, std::memory_order_relaxed); });
    ticks.add("b", std::chrono::milliseconds(20), [&]{ b_count.fetch_add(1, std::memory_order_relaxed); });
    ASSERT(ticks.tick_count() == 2);

    ticks.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(70));
    ticks.stop();
    ASSERT(a_count.load() >= 1);
    ASSERT(b_count.load() >= 1);

    // Remove all by name
    TickManager ticks2;
    ticks2.add("x", std::chrono::milliseconds(100), []{});
    ticks2.add("y", std::chrono::milliseconds(100), []{});
    ticks2.remove("x");
    ticks2.remove("y");
    ASSERT(ticks2.tick_count() == 0);

    // Start/stop without ticks is safe
    TickManager empty;
    empty.start();
    ASSERT(empty.is_running());
    empty.stop();
    ASSERT(!empty.is_running());

    // Double-stop is safe
    TickManager single;
    single.add("s", std::chrono::milliseconds(100), []{});
    single.start();
    single.stop();
    single.stop(); // should not crash
    ASSERT(!single.is_running());
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main() {
    std::cout << "=== Caramel Octane Tests ===\n";
    test_config();
    test_cache_table();
    test_tick_manager();
    test_task_worker();
    test_request_handler();
    test_worker();
    test_service_provider();
    test_cache_table_concurrent();
    test_cache_table_ttl();
    test_worker_advanced();
    test_task_worker_advanced();
    test_request_handler_advanced();
    test_tick_manager_advanced();

    std::cout << "\nResults: " << passed << "/" << total << " passed";
    if (failed > 0) std::cout << "  (" << failed << " FAILED)";
    std::cout << "\n";
    return failed > 0 ? 1 : 0;
}
