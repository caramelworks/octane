# Caramel Octane

C++ port of Laravel Octane — high-performance persistent application server.

## Overview
Octane keeps the application bootstrapped in memory, handling requests without
re-booting. In C++ this means a long-lived process with libuv event loop.

## Components
1. **worker** — Persistent worker process, app bootstrap once
2. **request_handler** — Map incoming HTTP to framework Request/Response
3. **task_worker** — Concurrent task execution (tick tasks, intervals)
4. **tick_manager** — Periodic callback registration
5. **cache_table** — In-memory shared key-value cache (Octane::table)
6. **config** — Workers count, max requests, listeners
7. **tests** — Unit tests
