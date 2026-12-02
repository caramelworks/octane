#pragma once
// caramel/octane/cache_table.hpp — Octane::table in-memory shared cache
//
// A thread-safe, persistent key-value store that lives in the worker process
// memory across requests. Equivalent to Laravel Octane's cache table.
//
// Usage:
//   auto& table = CacheTable::instance();
//   table.set("hits", "1");
//   auto val = table.get("hits");          // optional<string>
//   table.increment("hits");               // atomic integer increment
//   table.forget("hits");
//   table.flush();

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace caramel::octane {

struct CacheEntry {
    std::string value;
    // expiry == epoch means no expiry
    std::chrono::steady_clock::time_point expiry{};
    bool has_expiry = false;
};

class CacheTable {
public:
    // Global singleton (process-wide shared state)
    static CacheTable& instance() {
        static CacheTable inst;
        return inst;
    }

    // Store a string value, optionally with TTL
    void set(const std::string& key, std::string value,
             std::optional<std::chrono::seconds> ttl = std::nullopt) {
        std::lock_guard lock(mu_);
        CacheEntry entry;
        entry.value = std::move(value);
        if (ttl) {
            entry.has_expiry = true;
            entry.expiry = std::chrono::steady_clock::now() + *ttl;
        }
        data_[key] = std::move(entry);
    }

    // Retrieve a value; returns nullopt if missing or expired
    std::optional<std::string> get(const std::string& key) const {
        std::lock_guard lock(mu_);
        auto it = data_.find(key);
        if (it == data_.end()) return std::nullopt;
        if (it->second.has_expiry &&
            std::chrono::steady_clock::now() > it->second.expiry) {
            return std::nullopt;
        }
        return it->second.value;
    }

    // Get with default
    std::string get(const std::string& key, const std::string& default_val) const {
        return get(key).value_or(default_val);
    }

    // Check existence (and not expired)
    bool has(const std::string& key) const {
        return get(key).has_value();
    }

    // Remove a key
    void forget(const std::string& key) {
        std::lock_guard lock(mu_);
        data_.erase(key);
    }

    // Atomically increment an integer stored as string; returns new value
    std::int64_t increment(const std::string& key, std::int64_t by = 1) {
        std::lock_guard lock(mu_);
        auto it = data_.find(key);
        std::int64_t current = 0;
        if (it != data_.end() && !is_expired(it->second)) {
            try { current = std::stoll(it->second.value); } catch (...) {}
        }
        current += by;
        data_[key] = CacheEntry{ std::to_string(current), {}, false };
        return current;
    }

    // Atomically decrement an integer stored as string; returns new value
    std::int64_t decrement(const std::string& key, std::int64_t by = 1) {
        return increment(key, -by);
    }

    // Store if not present; returns true if stored
    bool add(const std::string& key, std::string value,
             std::optional<std::chrono::seconds> ttl = std::nullopt) {
        std::lock_guard lock(mu_);
        auto it = data_.find(key);
        if (it != data_.end() && !is_expired(it->second)) return false;
        CacheEntry entry;
        entry.value = std::move(value);
        if (ttl) {
            entry.has_expiry = true;
            entry.expiry = std::chrono::steady_clock::now() + *ttl;
        }
        data_[key] = std::move(entry);
        return true;
    }

    // Get and delete atomically
    std::optional<std::string> pull(const std::string& key) {
        std::lock_guard lock(mu_);
        auto it = data_.find(key);
        if (it == data_.end()) return std::nullopt;
        if (is_expired(it->second)) { data_.erase(it); return std::nullopt; }
        std::string val = std::move(it->second.value);
        data_.erase(it);
        return val;
    }

    // Get or store (remember pattern)
    std::string remember(const std::string& key,
                         std::optional<std::chrono::seconds> ttl,
                         std::function<std::string()> callback) {
        if (auto v = get(key)) return *v;
        auto val = callback();
        set(key, val, ttl);
        return val;
    }

    // Clear all entries
    void flush() {
        std::lock_guard lock(mu_);
        data_.clear();
    }

    // Number of non-expired entries
    std::size_t count() const {
        std::lock_guard lock(mu_);
        std::size_t n = 0;
        auto now = std::chrono::steady_clock::now();
        for (auto& [k, e] : data_) {
            if (!e.has_expiry || now <= e.expiry) ++n;
        }
        return n;
    }

    // Remove expired entries (prune manually)
    void prune() {
        std::lock_guard lock(mu_);
        auto now = std::chrono::steady_clock::now();
        for (auto it = data_.begin(); it != data_.end(); ) {
            if (it->second.has_expiry && now > it->second.expiry)
                it = data_.erase(it);
            else
                ++it;
        }
    }

    // Public constructor — allows both singleton use and local test instances.
    CacheTable() = default;

private:
    static bool is_expired(const CacheEntry& e) {
        return e.has_expiry && std::chrono::steady_clock::now() > e.expiry;
    }

    mutable std::mutex mu_;
    std::unordered_map<std::string, CacheEntry> data_;
};

} // namespace caramel::octane
