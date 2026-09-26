/********************************************************************************
 * Copyright (c) 2026 Contributors to the Eclipse Foundation
 *
 * See the NOTICE file(s) distributed with this work for additional
 * information regarding copyright ownership.
 *
 * This program and the accompanying materials are made available under the
 * terms of the Apache License Version 2.0 which is available at
 * https://www.apache.org/licenses/LICENSE-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ********************************************************************************/

///
/// \file
/// \brief Drop-in replacements for the C++ threading facilities, usable without libc++ thread support.
///
/// EB corbos Linux for Safety Applications builds high-integrity (HI) applications against lisa-libcxx,
/// an LLVM libc++ built with LIBCXX_ENABLE_THREADS=OFF and LIBCXX_ENABLE_MONOTONIC_CLOCK=OFF. Then
/// <thread>, <mutex> (except the lock wrappers), <shared_mutex>, <condition_variable> and
/// std::chrono::steady_clock do not exist. On top of that, the MoniLisa hypervisor monitor does not
/// allow the futex syscall for HI applications, so blocking synchronization must not sleep in the kernel.
///
/// score::cpp::compat provides the same names:
/// - With a standard library that has thread support, they are plain aliases of the std types.
/// - Without it, they are implemented on POSIX (pthread_create, clock_gettime, nanosleep, sched_yield):
///   mutexes spin and yield, condition variables poll (notify is a no-op, waiters re-check every
///   kPollInterval), sleeping uses nanosleep. None of this uses futex, except pthread_join/thread exit.
///

#ifndef SCORE_LANGUAGE_FUTURECPP_THREAD_COMPAT_HPP
#define SCORE_LANGUAGE_FUTURECPP_THREAD_COMPAT_HPP

#include <version>

#if defined(_LIBCPP_VERSION) && ((defined(_LIBCPP_HAS_THREADS) && !_LIBCPP_HAS_THREADS) || defined(_LIBCPP_HAS_NO_THREADS))
#define SCORE_CPP_HAS_STD_THREADS 0
#else
#define SCORE_CPP_HAS_STD_THREADS 1
#endif

#if defined(_LIBCPP_VERSION) &&                                                                                      \
    ((defined(_LIBCPP_HAS_MONOTONIC_CLOCK) && !_LIBCPP_HAS_MONOTONIC_CLOCK) || defined(_LIBCPP_HAS_NO_MONOTONIC_CLOCK))
#define SCORE_CPP_HAS_STD_STEADY_CLOCK 0
#else
#define SCORE_CPP_HAS_STD_STEADY_CLOCK 1
#endif

#include <chrono>
#include <mutex> // std::lock_guard and std::unique_lock exist even without thread support

#if SCORE_CPP_HAS_STD_THREADS
#include <condition_variable>
#include <shared_mutex>
#include <thread>
#else
#include <score/private/execution/spin_mutex.hpp>

#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>
#endif

namespace score::cpp
{
namespace compat
{

#if SCORE_CPP_HAS_STD_STEADY_CLOCK
using steady_clock = std::chrono::steady_clock;
#else
/// \brief Monotonic clock on top of clock_gettime(CLOCK_MONOTONIC), for libc++ without monotonic clock support.
struct steady_clock
{
    using duration = std::chrono::nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<steady_clock, duration>;
    static constexpr bool is_steady = true;

    static time_point now() noexcept
    {
        constexpr rep nanoseconds_per_second{1000000000};
        struct timespec ts{};
        static_cast<void>(::clock_gettime(CLOCK_MONOTONIC, &ts));
        return time_point{duration{(static_cast<rep>(ts.tv_sec) * nanoseconds_per_second) + ts.tv_nsec}};
    }
};
#endif

#if SCORE_CPP_HAS_STD_THREADS

using mutex = std::mutex;
using shared_mutex = std::shared_mutex;
template <typename Mutex>
using shared_lock = std::shared_lock<Mutex>;
using cv_status = std::cv_status;
using condition_variable = std::condition_variable;
using condition_variable_any = std::condition_variable_any;
using thread = std::thread;

namespace this_thread
{
using std::this_thread::get_id;
using std::this_thread::sleep_for;
using std::this_thread::sleep_until;
using std::this_thread::yield;
} // namespace this_thread

#else

/// \brief Spins with exponential backoff and then sched_yield(); never sleeps in futex.
using mutex = score::cpp::execution::detail::spin_mutex;

/// \brief Reader/writer spin lock: state_ is -1 while a writer holds it, otherwise the number of readers.
class shared_mutex
{
public:
    shared_mutex() noexcept = default;
    ~shared_mutex() noexcept = default;
    shared_mutex(const shared_mutex&) = delete;
    shared_mutex& operator=(const shared_mutex&) = delete;
    shared_mutex(shared_mutex&&) = delete;
    shared_mutex& operator=(shared_mutex&&) = delete;

    void lock() noexcept
    {
        while (!try_lock())
        {
            static_cast<void>(::sched_yield());
        }
    }

    bool try_lock() noexcept
    {
        std::int32_t expected{0};
        return state_.compare_exchange_strong(expected, -1, std::memory_order_acquire, std::memory_order_relaxed);
    }

    void unlock() noexcept { state_.store(0, std::memory_order_release); }

    void lock_shared() noexcept
    {
        while (!try_lock_shared())
        {
            static_cast<void>(::sched_yield());
        }
    }

    bool try_lock_shared() noexcept
    {
        std::int32_t current{state_.load(std::memory_order_relaxed)};
        while (current >= 0)
        {
            if (state_.compare_exchange_weak(current, current + 1, std::memory_order_acquire, std::memory_order_relaxed))
            {
                return true;
            }
        }
        return false;
    }

    void unlock_shared() noexcept { static_cast<void>(state_.fetch_sub(1, std::memory_order_release)); }

private:
    std::atomic<std::int32_t> state_{0};
};

/// \brief Minimal std::shared_lock replacement (RAII lock_shared/unlock_shared).
template <typename Mutex>
class shared_lock
{
public:
    using mutex_type = Mutex;

    explicit shared_lock(Mutex& m) : mutex_{&m}, owns_{true} { mutex_->lock_shared(); }
    shared_lock(Mutex& m, std::defer_lock_t) noexcept : mutex_{&m}, owns_{false} {}
    shared_lock(Mutex& m, std::try_to_lock_t) : mutex_{&m}, owns_{m.try_lock_shared()} {}
    shared_lock(Mutex& m, std::adopt_lock_t) noexcept : mutex_{&m}, owns_{true} {}
    ~shared_lock()
    {
        if (owns_)
        {
            mutex_->unlock_shared();
        }
    }
    shared_lock(const shared_lock&) = delete;
    shared_lock& operator=(const shared_lock&) = delete;
    shared_lock(shared_lock&& other) noexcept : mutex_{other.mutex_}, owns_{other.owns_}
    {
        other.mutex_ = nullptr;
        other.owns_ = false;
    }
    shared_lock& operator=(shared_lock&& other) noexcept
    {
        if (owns_)
        {
            mutex_->unlock_shared();
        }
        mutex_ = other.mutex_;
        owns_ = other.owns_;
        other.mutex_ = nullptr;
        other.owns_ = false;
        return *this;
    }

    void lock()
    {
        mutex_->lock_shared();
        owns_ = true;
    }
    bool try_lock()
    {
        owns_ = mutex_->try_lock_shared();
        return owns_;
    }
    void unlock()
    {
        mutex_->unlock_shared();
        owns_ = false;
    }
    bool owns_lock() const noexcept { return owns_; }
    explicit operator bool() const noexcept { return owns_; }
    Mutex* mutex() const noexcept { return mutex_; }

private:
    Mutex* mutex_;
    bool owns_;
};

enum class cv_status
{
    no_timeout,
    timeout
};

/// \brief POSIX thread with the std::thread interface. Destroying a joinable thread terminates, like std::thread.
class thread
{
public:
    class id
    {
    public:
        id() noexcept = default;
        explicit id(const ::pthread_t handle) noexcept : handle_{handle}, valid_{true} {}

        friend bool operator==(const id lhs, const id rhs) noexcept
        {
            return (lhs.valid_ == rhs.valid_) && ((!lhs.valid_) || (::pthread_equal(lhs.handle_, rhs.handle_) != 0));
        }
        friend bool operator!=(const id lhs, const id rhs) noexcept { return !(lhs == rhs); }

    private:
        ::pthread_t handle_{};
        bool valid_{false};
    };

    using native_handle_type = ::pthread_t;

    thread() noexcept = default;

    template <typename F,
              typename... Args,
              typename = std::enable_if_t<!std::is_same<std::decay_t<F>, thread>::value>>
    explicit thread(F&& f, Args&&... args)
    {
        using State = std::tuple<std::decay_t<F>, std::decay_t<Args>...>;
        auto state = std::make_unique<State>(std::forward<F>(f), std::forward<Args>(args)...);
        if (::pthread_create(&handle_, nullptr, &thread::entry<State>, state.get()) != 0)
        {
            std::terminate();
        }
        static_cast<void>(state.release());
        joinable_ = true;
    }

    ~thread()
    {
        if (joinable_)
        {
            std::terminate();
        }
    }

    thread(const thread&) = delete;
    thread& operator=(const thread&) = delete;
    thread(thread&& other) noexcept : handle_{other.handle_}, joinable_{other.joinable_} { other.joinable_ = false; }
    thread& operator=(thread&& other) noexcept
    {
        if (joinable_)
        {
            std::terminate();
        }
        handle_ = other.handle_;
        joinable_ = other.joinable_;
        other.joinable_ = false;
        return *this;
    }

    bool joinable() const noexcept { return joinable_; }
    id get_id() const noexcept { return joinable_ ? id{handle_} : id{}; }
    native_handle_type native_handle() noexcept { return handle_; }

    void join()
    {
        if ((!joinable_) || (::pthread_join(handle_, nullptr) != 0))
        {
            std::terminate();
        }
        joinable_ = false;
    }

    void detach()
    {
        if ((!joinable_) || (::pthread_detach(handle_) != 0))
        {
            std::terminate();
        }
        joinable_ = false;
    }

    void swap(thread& other) noexcept
    {
        std::swap(handle_, other.handle_);
        std::swap(joinable_, other.joinable_);
    }

    static unsigned int hardware_concurrency() noexcept
    {
        const long count{::sysconf(_SC_NPROCESSORS_ONLN)};
        return (count > 0) ? static_cast<unsigned int>(count) : 0U;
    }

private:
    template <typename State>
    static void* entry(void* arg) noexcept
    {
        const std::unique_ptr<State> state{static_cast<State*>(arg)};
        std::apply([](auto& function, auto&... arguments) { std::invoke(std::move(function), std::move(arguments)...); },
                   *state);
        return nullptr;
    }

    ::pthread_t handle_{};
    bool joinable_{false};
};

namespace this_thread
{

inline thread::id get_id() noexcept { return thread::id{::pthread_self()}; }

inline void yield() noexcept { static_cast<void>(::sched_yield()); }

/// \brief Sleeps with nanosleep (allowed for HI apps; clock_nanosleep is not). Very long durations are
/// capped at one day per call, which callers that sleep in a loop do not notice.
template <typename Rep, typename Period>
void sleep_for(const std::chrono::duration<Rep, Period>& duration)
{
    constexpr std::chrono::hours max_sleep{24};
    if (duration <= std::chrono::duration<Rep, Period>::zero())
    {
        return;
    }
    auto nanoseconds = (duration > max_sleep) ? std::chrono::nanoseconds{max_sleep}
                                              : std::chrono::duration_cast<std::chrono::nanoseconds>(duration);
    if (nanoseconds < duration)
    {
        ++nanoseconds;
    }

    constexpr std::int64_t nanoseconds_per_second{1000000000};
    struct timespec request{static_cast<time_t>(nanoseconds.count() / nanoseconds_per_second),
                            static_cast<long>(nanoseconds.count() % nanoseconds_per_second)};
    struct timespec remaining{};
    while ((::nanosleep(&request, &remaining) != 0) && (errno == EINTR))
    {
        request = remaining;
    }
}

template <typename Clock, typename Duration>
void sleep_until(const std::chrono::time_point<Clock, Duration>& deadline)
{
    auto now = Clock::now();
    while (now < deadline)
    {
        sleep_for(deadline - now);
        now = Clock::now();
    }
}

} // namespace this_thread

/// \brief Condition variable that polls instead of blocking in futex.
///
/// \details notify_one()/notify_all() do nothing; a waiter releases the lock, sleeps for kPollInterval,
/// re-acquires the lock and returns (a spurious wake-up, which the standard allows). Waits with a
/// predicate therefore behave like the std ones, with up to kPollInterval extra latency.
class condition_variable_any
{
public:
    static constexpr std::chrono::milliseconds kPollInterval{1};

    condition_variable_any() noexcept = default;
    ~condition_variable_any() noexcept = default;
    condition_variable_any(const condition_variable_any&) = delete;
    condition_variable_any& operator=(const condition_variable_any&) = delete;
    condition_variable_any(condition_variable_any&&) = delete;
    condition_variable_any& operator=(condition_variable_any&&) = delete;

    void notify_one() noexcept {}
    void notify_all() noexcept {}

    template <typename Lock>
    void wait(Lock& lock)
    {
        poll_once(lock);
    }

    template <typename Lock, typename Predicate>
    void wait(Lock& lock, Predicate predicate)
    {
        while (!predicate())
        {
            poll_once(lock);
        }
    }

    template <typename Lock, typename Clock, typename Duration>
    cv_status wait_until(Lock& lock, const std::chrono::time_point<Clock, Duration>& deadline)
    {
        if (Clock::now() >= deadline)
        {
            return cv_status::timeout;
        }
        poll_once(lock);
        return (Clock::now() >= deadline) ? cv_status::timeout : cv_status::no_timeout;
    }

    template <typename Lock, typename Clock, typename Duration, typename Predicate>
    bool wait_until(Lock& lock, const std::chrono::time_point<Clock, Duration>& deadline, Predicate predicate)
    {
        while (!predicate())
        {
            if (Clock::now() >= deadline)
            {
                return predicate();
            }
            poll_once(lock);
        }
        return true;
    }

    template <typename Lock, typename Rep, typename Period>
    cv_status wait_for(Lock& lock, const std::chrono::duration<Rep, Period>& timeout)
    {
        return wait_until(lock, steady_clock::now() + clamp(timeout));
    }

    template <typename Lock, typename Rep, typename Period, typename Predicate>
    bool wait_for(Lock& lock, const std::chrono::duration<Rep, Period>& timeout, Predicate predicate)
    {
        return wait_until(lock, steady_clock::now() + clamp(timeout), std::move(predicate));
    }

private:
    template <typename Lock>
    static void poll_once(Lock& lock)
    {
        lock.unlock();
        this_thread::sleep_for(kPollInterval);
        lock.lock();
    }

    /// Avoids overflow of now() + duration::max(), which callers use to mean "forever".
    template <typename Rep, typename Period>
    static steady_clock::duration clamp(const std::chrono::duration<Rep, Period>& timeout)
    {
        constexpr std::chrono::hours forever{24 * 365 * 100};
        return (timeout > forever) ? std::chrono::duration_cast<steady_clock::duration>(forever)
                                   : std::chrono::duration_cast<steady_clock::duration>(timeout);
    }
};

using condition_variable = condition_variable_any;

#endif // SCORE_CPP_HAS_STD_THREADS

} // namespace compat
} // namespace score::cpp

#endif // SCORE_LANGUAGE_FUTURECPP_THREAD_COMPAT_HPP
