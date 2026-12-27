#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

struct EnumBatchMetrics {
    uint64_t callbackUs = 0;
    uint64_t callbackCount = 0;
    uint64_t filteredDevices = 0;
    uint64_t wmiExecCalls = 0;
    uint64_t wmiExecUs = 0;
    uint64_t wmiNextCalls = 0;
    uint64_t wmiNextUs = 0;
    uint64_t wmiRows = 0;
    uint64_t wmiGetCalls = 0;
    uint64_t wmiGetUs = 0;
    uint64_t wmiLogUs = 0;
};

inline thread_local EnumBatchMetrics* activeEnumBatch = nullptr;
inline std::atomic<uint64_t> enumBatchSequence{0};

inline uint64_t qpcMicroseconds() {
    static const uint64_t frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return static_cast<uint64_t>(value.QuadPart);
    }();
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    const uint64_t ticks = static_cast<uint64_t>(value.QuadPart);
    return (ticks / frequency) * 1000000 + ((ticks % frequency) * 1000000) / frequency;
}

class ScopedEnumBatch {
public:
    explicit ScopedEnumBatch(EnumBatchMetrics& metrics) : m_previous(activeEnumBatch) {
        activeEnumBatch = &metrics;
    }
    ~ScopedEnumBatch() { activeEnumBatch = m_previous; }
    ScopedEnumBatch(const ScopedEnumBatch&) = delete;
    ScopedEnumBatch& operator=(const ScopedEnumBatch&) = delete;

private:
    EnumBatchMetrics* m_previous;
};
