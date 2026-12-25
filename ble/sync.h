#pragma once

#include <cstdint>
#include <mutex>

// Linearize notifications and read completion on the same lock. A new
// instance belongs to exactly one GATT connection.
class SnapshotGate {
    std::mutex lock;
    uint64_t revision = 0;
    bool closed = false;
public:
    uint64_t beginRead() {
        std::lock_guard guard(lock);
        return revision;
    }
    template<class Emit>
    void notify(Emit emit) {
        std::lock_guard guard(lock);
        if (closed) return;
        ++revision;
        emit();
    }
    template<class Emit>
    bool finishRead(uint64_t before, Emit emit) {
        std::lock_guard guard(lock);
        if (closed || before != revision) return false;
        emit();
        return true;
    }
    void close() {
        std::lock_guard guard(lock);
        closed = true;
    }
};
