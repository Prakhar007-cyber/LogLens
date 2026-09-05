#pragma once

// Readers-writer lock.
//
// On Linux/macOS this is std::shared_mutex. On Windows with MinGW,
// std::shared_mutex is implemented on winpthreads' pthread_rwlock, which we
// observed letting two writers in at once under heavy contention (heap
// corruption in the concurrent index test). There we use the native Slim
// Reader/Writer lock instead, which is also smaller and faster.
// Satisfies SharedLockable, so std::unique_lock / std::shared_lock work.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <shared_mutex>
#endif

namespace loglens {

#ifdef _WIN32
class SharedMutex {
public:
    SharedMutex() noexcept { InitializeSRWLock(&lock_); }
    SharedMutex(const SharedMutex&) = delete;
    SharedMutex& operator=(const SharedMutex&) = delete;

    void lock() noexcept { AcquireSRWLockExclusive(&lock_); }
    bool try_lock() noexcept { return TryAcquireSRWLockExclusive(&lock_) != 0; }
    void unlock() noexcept { ReleaseSRWLockExclusive(&lock_); }
    void lock_shared() noexcept { AcquireSRWLockShared(&lock_); }
    bool try_lock_shared() noexcept { return TryAcquireSRWLockShared(&lock_) != 0; }
    void unlock_shared() noexcept { ReleaseSRWLockShared(&lock_); }

private:
    SRWLOCK lock_;
};
#else
using SharedMutex = std::shared_mutex;
#endif

}  // namespace loglens
