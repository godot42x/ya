/**
 * @file StaticInitProfiler.h
 * @brief 静态变量初始化性能分析器
 *
 * 统计全局静态变量初始化的总耗时，帮助定位启动性能瓶颈。
 * 支持：
 * - 总耗时统计（从第一个静态变量初始化到最后一个）
 * - 单个变量耗时统计（可选）
 * - 跨平台（MSVC/GCC/Clang）
 */

#pragma once

#include "Core/Profiling/Profiling.h"

#include "Core/Common/FWD-std.h"
namespace ya::profiling
{

namespace detail
{
YA_CORE_API extern void refMStartMSVC();
} // namespace detail

/**
 * @brief 静态初始化性能分析器
 *
 * 使用方法：
 * 1. 自动统计总耗时（无需手动调用，启动时自动输出）
 * 2. 可选：使用 YA_PROFILE_STATIC_INIT 宏标记慢变量
 */

class StaticInitProfiler
{
  public:
    // MSVC: 使用单独的 .cpp 文件来确保起始标记翻译单元被链接进来。
    static void refOBJ()
    {
#ifdef _MSC_VER
        detail::refMStartMSVC();
#endif
    }

    static YA_CORE_API void ensureStarted();
    static YA_CORE_API void reset();


    // ========================================================================
    // 总耗时统计（自动执行）
    // ========================================================================

    /// 记录静态初始化开始时间（编译器保证最早执行）
    static YA_CORE_API void recordStart();

    /// 记录静态初始化结束时间（编译器保证最晚执行）
    static YA_CORE_API void recordEnd();

    /// 获取总耗时（纳秒）
    static YA_CORE_API uint64_t getTotalNanoseconds();

    /// 获取总耗时（毫秒）
    static YA_CORE_API double getTotalMilliseconds();

    /// 打印统计报告
    static YA_CORE_API void printReport();

    // ========================================================================
    // 单个变量耗时统计（可选）
    // ========================================================================

    /// 记录单个变量初始化耗时
    static YA_CORE_API void recordVariable(const std::string &name, uint64_t nanoseconds);

    /// 获取所有变量的初始化记录
    struct VariableRecord
    {
        std::string name;
        uint64_t    nanoseconds;
        double      milliseconds;
    };
    static YA_CORE_API std::vector<VariableRecord> getVariableRecords();

  private:
    // 原子变量存储时间戳（线程安全）
    static std::atomic<uint64_t> _startTimeNs;
    static std::atomic<uint64_t> _endTimeNs;
    static std::atomic<bool>     _hasStarted;
    static std::atomic<bool>     _hasEnded;

    // 单个变量记录（需要锁保护）
    static std::vector<VariableRecord> _records;
    static std::mutex                  _recordsMutex;

    // 辅助函数：获取当前时间戳（纳秒）
    static uint64_t getNowNanoseconds();

    static std::string nowTimeString();
};

/**
 * @brief 单个静态变量计时器（RAII 封装）
 *
 * 使用示例：
 * ```cpp
 * static int slowVar = []() {
 *     YA_PROFILE_STATIC_INIT("MyClass::slowVar");
 *     // 耗时的初始化代码
 *     return heavyComputation();
 * }();
 * ```
 */
class StaticInitTimer
{
  public:
    explicit YA_CORE_API StaticInitTimer(const std::string &varName);
    YA_CORE_API ~StaticInitTimer();

  private:
    std::string                                    _varName;
    std::chrono::high_resolution_clock::time_point _start;
};

} // namespace ya::profiling


/// 标记单个静态变量的初始化（自动计时）
#if defined(YA_PROFILING_DISABLED)
    #define YA_PROFILE_STATIC_INIT(varName) do { (void)sizeof(varName); } while (0)
#else
    #define YA_PROFILE_STATIC_INIT(varName) \
        ya::profiling::StaticInitTimer __static_init_timer_##__LINE__(varName)
#endif

// ============================================================================
// 编译器特定的宏定义
//
// 注意：MSVC 下无法保证 100% 在所有静态变量之前/之后执行，
// 但对于大多数情况已足够准确（误差通常在微秒级别）
// ============================================================================

#if defined(__GNUC__) || defined(__clang__)
  // GCC/Clang：使用 constructor 优先级（101 = 早，65535 = 晚）
namespace ya::profiling::detail
{
__attribute__((constructor(101))) static void __static_init_start() { StaticInitProfiler::recordStart(); }
} // namespace ya::profiling::detail

namespace ya::profiling::detail
{
__attribute__((constructor(65535))) static void __static_init_end() { StaticInitProfiler::recordEnd(); }
} // namespace ya::profiling::detail

#elif !defined(_MSC_VER)
  // 标准 C++ 回退方案（使用全局对象构造顺序）
  //
  // 这两个标记按 TU 各一份是语义要求，不是遗漏：每个包含本头的 TU 在自身静态
  // 初始化时调用一次 recordStart/recordEnd，而 recordStart 用 compare_exchange
  // 只接受第一个调用者——所以“最早的那个静态初始化”才是被记录的时刻。改成一份
  // out-of-line 共享对象后，只有拥有它的那个镜像会执行构造，记录到的开始时刻会
  // 晚于其它镜像里真正的首个静态初始化，这个分析器就在量错东西。
  // 顺带：当前只有既非 GCC/Clang 也非 MSVC 的编译器走到这一支。
  // image-state-waiver: 每 TU 一份正是它要的语义；共享一份会把首个静态初始化记晚
namespace ya::profiling::detail
{
struct StaticInitStartMarker
{
    StaticInitStartMarker() { StaticInitProfiler::recordStart(); }
};
// image-state-waiver: 每 TU 一份正是它要的语义（理由见上）；共享一份会把首个静态初始化记晚
inline static StaticInitStartMarker __static_init_start_obj;
} // namespace ya::profiling::detail

    #define YA_STATIC_INIT_END_FUNC()
namespace ya::profiling::detail
{
struct StaticInitEndMarker
{
    ~StaticInitEndMarker() { StaticInitProfiler::recordEnd(); }
};
// image-state-waiver: 同上——首个 recordEnd 生效，每 TU 一份才能取到最晚的那次析构
inline static StaticInitEndMarker __static_init_end_obj;
} // namespace ya::profiling::detail
#endif
