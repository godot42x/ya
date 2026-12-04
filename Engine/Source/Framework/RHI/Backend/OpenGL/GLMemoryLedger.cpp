#include "GLMemoryLedger.h"

#include "Core/Log.h"

#include <algorithm>
#include <cstdlib>
#include <format>

namespace ya
{
namespace gl
{


namespace
{

constexpr auto kSampleInterval = std::chrono::seconds(15);

} // namespace

bool glCensusEnabled()
{
    static const bool enabled = std::getenv("YA_GL_CENSUS") != nullptr;
    return enabled;
}

GLMemoryLedger& GLMemoryLedger::get()
{
    static GLMemoryLedger ledger;
    return ledger;
}

void GLMemoryLedger::add(EGpuMemoryClass::T memoryClass, uint64_t bytes, int32_t delta)
{
    if (memoryClass == EGpuMemoryClass::Auto
        || memoryClass >= kGpuMemoryClassCount + 1u) {
        YA_CORE_ERROR("[OpenGL] gpu memory: class {} is not a bucket; the allocation is not counted",
                      static_cast<int>(memoryClass));
        return;
    }
    FGpuMemoryClassUsage& usage = _byClass[gpuMemoryClassIndex(memoryClass)];
    if (delta > 0) {
        usage.bytes += bytes;
        usage.allocationCount += static_cast<uint32_t>(delta);
        FGpuMemoryClassUsage& peak = _peakByClass[gpuMemoryClassIndex(memoryClass)];
        if (usage.bytes > peak.bytes) {
            peak.bytes           = usage.bytes;
            peak.allocationCount = usage.allocationCount;
        }
        return;
    }
    if (usage.allocationCount == 0) {
        // Releasing something this ledger never saw (a wrapped object, an imported texture) would
        // push the count negative and make the next report lie; the class is left alone instead.
        YA_CORE_WARN("[OpenGL] gpu memory: release of {} bytes from an empty class {}", bytes,
                     toGpuMemoryClassLabel(memoryClass));
        return;
    }
    usage.allocationCount -= 1;
    usage.bytes -= std::min(usage.bytes, bytes);
}

void GLMemoryLedger::addImage(EGpuMemoryClass::T requested, EImageUsage::T usage, uint64_t bytes,
                              std::string_view label)
{
    add(resolveGpuMemoryClass(requested, usage), bytes, +1);
    // A large allocation is the one worth naming while a soak is running: the class totals say a
    // class grows, this line says which image grew it.
    if (glCensusEnabled() && bytes >= 8u * 1024u * 1024u) {
        YA_CORE_INFO("[OpenGL] gpu memory: +{:.1f} MiB image '{}'",
                     static_cast<double>(bytes) / (1024.0 * 1024.0), label);
    }
}

void GLMemoryLedger::releaseImage(EGpuMemoryClass::T requested, EImageUsage::T usage, uint64_t bytes)
{
    add(resolveGpuMemoryClass(requested, usage), bytes, -1);
}

void GLMemoryLedger::addBuffer(EGpuMemoryClass::T requested, EMemoryUsage memoryUsage, uint64_t bytes)
{
    add(resolveGpuMemoryClass(requested, memoryUsage), bytes, +1);
}

void GLMemoryLedger::releaseBuffer(EGpuMemoryClass::T requested, EMemoryUsage memoryUsage, uint64_t bytes)
{
    add(resolveGpuMemoryClass(requested, memoryUsage), bytes, -1);
}

FGpuMemoryStats GLMemoryLedger::snapshot() const
{
    FGpuMemoryStats stats;
    stats.bSupported = true;
    stats.byClass    = _byClass;
    return stats;
}

void GLMemoryLedger::sampleIfDue()
{
    if (!glCensusEnabled()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (_lastSample.time_since_epoch().count() != 0 && now - _lastSample < kSampleInterval) {
        return;
    }
    _lastSample = now;
    logSample();
}

void GLMemoryLedger::logSample() const
{
    std::string line;
    double      totalMiB = 0.0;
    for (const EGpuMemoryClass::T memoryClass : kGpuMemoryClasses) {
        const FGpuMemoryClassUsage& usage = _byClass[gpuMemoryClassIndex(memoryClass)];
        totalMiB += static_cast<double>(usage.bytes) / (1024.0 * 1024.0);
        if (usage.allocationCount == 0) {
            continue;
        }
        line += std::format(" {}={:.1f}({})", toGpuMemoryClassLabel(memoryClass),
                            static_cast<double>(usage.bytes) / (1024.0 * 1024.0), usage.allocationCount);
    }
    YA_CORE_INFO("[OpenGL] gpu memory sample:{} total={:.1f}", line, totalMiB);
}

void GLMemoryLedger::logSummary() const
{
    uint64_t totalPeakBytes = 0;
    uint32_t totalPeakCount = 0;
    for (const EGpuMemoryClass::T memoryClass : kGpuMemoryClasses) {
        const FGpuMemoryClassUsage& peak = _peakByClass[gpuMemoryClassIndex(memoryClass)];
        totalPeakBytes += peak.bytes;
        totalPeakCount += peak.allocationCount;
        if (peak.allocationCount == 0) {
            continue;
        }
        YA_CORE_INFO("[OpenGL] gpu memory '{}': peak {} allocations, {:.1f} MiB",
                     toGpuMemoryClassLabel(memoryClass),
                     peak.allocationCount,
                     static_cast<double>(peak.bytes) / (1024.0 * 1024.0));
    }
    YA_CORE_INFO("[OpenGL] gpu memory total: peak {} allocations, {:.1f} MiB", totalPeakCount,
                 static_cast<double>(totalPeakBytes) / (1024.0 * 1024.0));
}

} // namespace gl
} // namespace ya
