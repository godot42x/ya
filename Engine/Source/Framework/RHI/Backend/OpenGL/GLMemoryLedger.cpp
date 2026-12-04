#include "GLMemoryLedger.h"

#include "Core/Log.h"

#include <algorithm>
#include <format>

namespace ya
{
namespace gl
{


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

void GLMemoryLedger::addImage(EGpuMemoryClass::T requested, EImageUsage::T usage, uint64_t bytes)
{
    add(resolveGpuMemoryClass(requested, usage), bytes, +1);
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
