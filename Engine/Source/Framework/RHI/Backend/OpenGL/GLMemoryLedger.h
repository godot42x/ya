#pragma once

#include "RHI/Core/GpuMemoryStats.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>

namespace ya
{
namespace gl
{

/// Whether the GL census diagnostics are switched on for this process (YA_GL_CENSUS).
[[nodiscard]] bool glCensusEnabled();


/// The GL backend's object/byte census.
///
/// GL has no allocator to ask, so resources register themselves here at create and release;
/// `getGpuMemoryStats` and the shutdown line read it. Per class, because "flat" is only a useful
/// statement per class: one large shadow map and a hundred small textures can each stay flat for
/// reasons the process RSS cannot tell apart.
class GLMemoryLedger
{
  public:
    static GLMemoryLedger& get();

    void addImage(EGpuMemoryClass::T requested, EImageUsage::T usage, uint64_t bytes, std::string_view label);
    void releaseImage(EGpuMemoryClass::T requested, EImageUsage::T usage, uint64_t bytes);
    void addBuffer(EGpuMemoryClass::T requested, EMemoryUsage memoryUsage, uint64_t bytes);
    void releaseBuffer(EGpuMemoryClass::T requested, EMemoryUsage memoryUsage, uint64_t bytes);

    [[nodiscard]] FGpuMemoryStats snapshot() const;

    /// One line per class that ever held anything: what is live now and the high-water mark.
    /// The live figure at shutdown is zero by construction (teardown releases first), so the peak
    /// is the number a soak run compares against -- and if the peak grows run over run, a class is
    /// accumulating even when RSS looks flat.
    void logSummary() const;

    /// One sample line every SAMPLE_INTERVAL while the census is on, called once per frame: a
    /// shutdown peak alone cannot say whether a class stayed flat, and only a series can.
    void sampleIfDue();

  private:
    void add(EGpuMemoryClass::T memoryClass, uint64_t bytes, int32_t delta);
    void logSample() const;

    std::array<FGpuMemoryClassUsage, kGpuMemoryClassCount> _byClass{};
    std::array<FGpuMemoryClassUsage, kGpuMemoryClassCount> _peakByClass{};
    std::chrono::steady_clock::time_point                 _lastSample{};};

} // namespace gl
} // namespace ya
