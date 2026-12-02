#pragma once
// caramel/octane/request_handler.hpp — Map raw HTTP bytes to framework types
//
// OctaneRequest / OctaneResponse are lightweight wrappers that map between the
// raw wire format (headers + body strings) and the framework's caramel::Request /
// caramel::Response types. The worker passes them through the app handler.
//
// In a real deployment the wire bytes come from an I/O layer (e.g. POSIX sockets);
// here we model the data-flow so the rest of Octane can function without libuv.

#include <chrono>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace caramel::octane {

// ---------------------------------------------------------------------------
// RawRequest — HTTP request as received from the network layer
// ---------------------------------------------------------------------------
struct RawRequest {
    std::string method;                                          // GET, POST, …
    std::string path;                                           // /users?page=1
    std::string body;
    std::unordered_map<std::string, std::string> headers;
    std::string remote_addr;
    std::chrono::steady_clock::time_point received_at =
        std::chrono::steady_clock::now();
};

// ---------------------------------------------------------------------------
// RawResponse — HTTP response to be serialised back over the wire
// ---------------------------------------------------------------------------
struct RawResponse {
    int status_code = 200;
    std::unordered_map<std::string, std::vector<std::string>> headers;
    std::string body;

    // Add / override a response header
    void set_header(const std::string& name, std::string value) {
        headers[name] = { std::move(value) };
    }

    // Append a header value (e.g. Set-Cookie can appear multiple times)
    void add_header(const std::string& name, std::string value) {
        headers[name].emplace_back(std::move(value));
    }

    // Serialise to HTTP/1.1 wire format (for testing / simple servers)
    std::string to_http() const {
        static const std::unordered_map<int, std::string> phrases{
            {200,"OK"},{201,"Created"},{204,"No Content"},
            {301,"Moved Permanently"},{302,"Found"},{304,"Not Modified"},
            {400,"Bad Request"},{401,"Unauthorized"},{403,"Forbidden"},
            {404,"Not Found"},{405,"Method Not Allowed"},{422,"Unprocessable Entity"},
            {429,"Too Many Requests"},{500,"Internal Server Error"},
            {503,"Service Unavailable"},
        };
        auto it = phrases.find(status_code);
        std::string phrase = (it != phrases.end()) ? it->second : "Unknown";

        std::ostringstream ss;
        ss << "HTTP/1.1 " << status_code << " " << phrase << "\r\n";
        for (auto& [name, values] : headers) {
            for (auto& v : values)
                ss << name << ": " << v << "\r\n";
        }
        if (headers.find("Content-Length") == headers.end())
            ss << "Content-Length: " << body.size() << "\r\n";
        ss << "\r\n" << body;
        return ss.str();
    }
};

// ---------------------------------------------------------------------------
// RequestHandler — the per-request pipeline callable
// ---------------------------------------------------------------------------
// A handler receives a RawRequest and returns a RawResponse. The worker
// invokes this once per request; the handler is responsible for routing,
// middleware, etc., using the framework internals.
using HandlerFn = std::function<RawResponse(const RawRequest&)>;

// ---------------------------------------------------------------------------
// RequestHandlerStats — per-handler aggregate statistics
// ---------------------------------------------------------------------------
struct RequestHandlerStats {
    std::atomic<std::uint64_t> requests_handled{0};
    std::atomic<std::uint64_t> requests_failed{0};
    std::atomic<std::uint64_t> total_duration_us{0}; // microseconds

    double avg_duration_ms() const {
        auto n = requests_handled.load();
        if (n == 0) return 0.0;
        return static_cast<double>(total_duration_us.load()) / n / 1000.0;
    }
};

// ---------------------------------------------------------------------------
// TracingRequestHandler — wraps another HandlerFn with timing + error tracking
// ---------------------------------------------------------------------------
class TracingRequestHandler {
public:
    explicit TracingRequestHandler(HandlerFn inner)
        : inner_(std::move(inner)) {}

    RawResponse handle(const RawRequest& req) {
        auto start = std::chrono::steady_clock::now();
        try {
            auto resp = inner_(req);
            auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start).count();
            stats_.requests_handled.fetch_add(1, std::memory_order_relaxed);
            stats_.total_duration_us.fetch_add(
                static_cast<std::uint64_t>(us), std::memory_order_relaxed);
            return resp;
        } catch (...) {
            stats_.requests_failed.fetch_add(1, std::memory_order_relaxed);
            RawResponse err;
            err.status_code = 500;
            err.body = "Internal Server Error";
            err.set_header("Content-Type", "text/plain");
            return err;
        }
    }

    const RequestHandlerStats& stats() const { return stats_; }

private:
    HandlerFn inner_;
    RequestHandlerStats stats_;
};

} // namespace caramel::octane
