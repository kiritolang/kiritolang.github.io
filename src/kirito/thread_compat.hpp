#ifndef KIRITO_THREAD_COMPAT_HPP
#define KIRITO_THREAD_COMPAT_HPP

// A joinable thread with at least the stack the interpreter's recursion limits assume (vm.hpp: 6 MB of 8).
// std::thread cannot ask for a size, and the OS default is smaller in places: 2 MB on Linux when the stack
// limit is unlimited, 512 KB on macOS, 128 KB with musl. On Windows std::thread uses the size the program was
// linked with, which is what the main thread has too.

#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#  include <thread>
#else
#  include <pthread.h>
#endif

namespace kirito::threadcompat {

#if defined(_WIN32)
using WorkerThread = std::thread;
#else
class WorkerThread {
public:
    static constexpr std::size_t kMinStackBytes = 8u * 1024 * 1024;

    WorkerThread() = default;
    explicit WorkerThread(std::function<void()> body) {
        auto owned = std::make_unique<std::function<void()>>(std::move(body));
        const Attributes attributes;
        check(::pthread_create(&id_, &attributes.raw, &entry, owned.get()));
        owned.release();   // entry() owns it now
        joinable_ = true;
    }
    WorkerThread(WorkerThread&& o) noexcept : id_(o.id_), joinable_(std::exchange(o.joinable_, false)) {}
    WorkerThread& operator=(WorkerThread&& o) noexcept {
        if (joinable_) std::terminate();   // as std::thread: losing a running thread is a bug
        id_ = o.id_;
        joinable_ = std::exchange(o.joinable_, false);
        return *this;
    }
    ~WorkerThread() { if (joinable_) std::terminate(); }
    bool joinable() const { return joinable_; }
    void join() { ::pthread_join(id_, nullptr); joinable_ = false; }

private:
    struct Attributes {
        pthread_attr_t raw;
        Attributes() {
            check(::pthread_attr_init(&raw));
            std::size_t size = 0;
            ::pthread_attr_getstacksize(&raw, &size);
            if (size < kMinStackBytes) ::pthread_attr_setstacksize(&raw, kMinStackBytes);
        }
        ~Attributes() { ::pthread_attr_destroy(&raw); }
        Attributes(const Attributes&) = delete;
        Attributes& operator=(const Attributes&) = delete;
    };
    static void check(int rc) { if (rc != 0) throw std::system_error(rc, std::generic_category()); }
    static void* entry(void* p) {
        std::unique_ptr<std::function<void()>> body(static_cast<std::function<void()>*>(p));
        (*body)();
        return nullptr;
    }
    pthread_t id_{};
    bool joinable_ = false;
};
#endif

}  // namespace kirito::threadcompat

#endif
