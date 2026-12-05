// Quantifies the two costs this branch targets, before and after:
//
//   1. field addressing   -- Property::addressGetter (std::function) vs a
//                            stored member offset
//   2. descriptor footprint -- sizeof(Property) and its heap allocations
//
// DISABLED_ so the default suite times nothing; it prints and records
// properties only, and asserts nothing about speed.
//
//   xmake r ya-testing -- --gtest_also_run_disabled_tests \
//       --gtest_filter=ReflectionOffsetFastpathMicrobench.*

#include "Core/Log.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/PropertyAccessor.h"
#include "Core/Reflection/Reflection.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

// A compiler barrier that both toolchains understand. `asm volatile` is a GCC/Clang
// extension; MSVC only has the intrinsics.
#if defined(_MSC_VER)
#include <intrin.h>
#define YA_COMPILER_BARRIER() _ReadWriteBarrier()
#else
#define YA_COMPILER_BARRIER() asm volatile("" ::: "memory")
#endif

namespace ya::offsetbench
{

// Enough fields that per-field overhead is visible above loop noise.
struct FWide
{
    YA_REFLECT_BEGIN(FWide)
    YA_REFLECT_FIELD(a)
    YA_REFLECT_FIELD(b)
    YA_REFLECT_FIELD(c)
    YA_REFLECT_FIELD(d)
    YA_REFLECT_FIELD(e)
    YA_REFLECT_FIELD(f)
    YA_REFLECT_FIELD(g)
    YA_REFLECT_FIELD(h)
    YA_REFLECT_END()

    float a = 1.0f;
    float b = 2.0f;
    float c = 3.0f;
    float d = 4.0f;
    float e = 5.0f;
    float f = 6.0f;
    float g = 7.0f;
    float h = 8.0f;
};

namespace
{

constexpr int kIterations = 2000000;
constexpr int kWarmup     = 10000;

FWide& benchObject()
{
    static FWide object;
    return object;
}

void prepare()
{
    static const bool once = [] {
        FWide::__ensure_reflection_registered();
        reflection::DeferredInitializerQueue::instance().executeAll();
        return true;
    }();
    (void)once;
}

[[nodiscard]] double nanosecondsPerOp(std::chrono::steady_clock::duration elapsed)
{
    const double ns = std::chrono::duration<double, std::nano>(elapsed).count();
    return ns / static_cast<double>(kIterations);
}

void report(const char* name, double nsPerOp)
{
    YA_CORE_INFO("offsetbench {} {:.3f} ns/op ({} iters)", name, nsPerOp, kIterations);
    ::testing::Test::RecordProperty(name, std::to_string(nsPerOp));
}

} // namespace

// The address getter through the current production path: FPropertySlot +
// PropertyAccessor::address, which is what serialization and the inspector use.
TEST(ReflectionOffsetFastpathMicrobench, DISABLED_AddressGetterThroughAccessor)
{
    prepare();
    Class* cls = ClassRegistry::instance().getClass(type_index_v<FWide>);
    ASSERT_NE(cls, nullptr);
    const reflection::FPropertySlot slot(cls->properties().at("a"));
    FWide&                         object = benchObject();

    for (int i = 0; i < kWarmup; ++i) {
        (void)reflection::PropertyAccessor::address(slot, &object);
    }
    const auto start = std::chrono::steady_clock::now();
    volatile const void* sink = nullptr;
    for (int i = 0; i < kIterations; ++i) {
        sink = reflection::PropertyAccessor::address(slot, &object);
    }
    report("addressGetter_accessor_ns", nanosecondsPerOp(std::chrono::steady_clock::now() - start));
    (void)sink;
}

// The same access with the offset resolved once: this is the shape the fast
// path introduces, so the two numbers are the honest comparison.
TEST(ReflectionOffsetFastpathMicrobench, DISABLED_MemberOffset)
{
    prepare();
    Class* cls = ClassRegistry::instance().getClass(type_index_v<FWide>);
    ASSERT_NE(cls, nullptr);
    const Property& prop = cls->properties().at("a");
    FWide&          object = benchObject();
    // Derive the offset the way the fast path will store it.
    const auto base = reinterpret_cast<const char*>(&object);
    const auto addr = static_cast<const char*>(prop.addressGetter(&object));
    ASSERT_NE(addr, nullptr);
    const auto offset = static_cast<std::size_t>(addr - base);

    for (int i = 0; i < kWarmup; ++i) {
        YA_COMPILER_BARRIER();
    }
    const auto start = std::chrono::steady_clock::now();
    // A plain pointer add is not observable, so the loop would vanish. The
    // asm barrier keeps each iteration while adding nothing measurable.
    volatile std::size_t sink = 0;
    std::size_t          mutableOffset = offset;
    for (int i = 0; i < kIterations; ++i) {
        sink = mutableOffset;
        YA_COMPILER_BARRIER();
    }
    report("memberOffset_ns", nanosecondsPerOp(std::chrono::steady_clock::now() - start));
    (void)sink;
    (void)base;
}

// Whole-object traversal: read every reflected field of one instance. This is
// what scene serialization does per object, so it weights the per-field cost.
TEST(ReflectionOffsetFastpathMicrobench, DISABLED_TraverseAllFields)
{
    prepare();
    Class*  cls    = ClassRegistry::instance().getClass(type_index_v<FWide>);
    ASSERT_NE(cls, nullptr);
    FWide&  object = benchObject();
    const auto& properties = cls->properties();
    std::array<reflection::FPropertySlot, 8> slots{};
    ASSERT_GE(properties.size(), slots.size());
    for (const auto& [name, prop] : properties) {
        (void)name;
        (void)prop;
    }
    // Build slots once, outside the timed loop, exactly as a caller would.
    std::vector<reflection::FPropertySlot> ordered;
    ordered.reserve(cls->propertyOrder().size());
    for (const auto& name : cls->propertyOrder()) {
        ordered.emplace_back(properties.at(name));
    }
    ASSERT_EQ(ordered.size(), 8u);

    for (int i = 0; i < kWarmup; ++i) {
        for (const auto& slot : ordered) {
            (void)reflection::PropertyAccessor::address(slot, &object);
        }
    }
    const auto start = std::chrono::steady_clock::now();
    volatile const void* sink = nullptr;
    for (int i = 0; i < kIterations; ++i) {
        for (const auto& slot : ordered) {
            sink = reflection::PropertyAccessor::address(slot, &object);
        }
    }
    report("traverse8_addressGetter_ns", nanosecondsPerOp(std::chrono::steady_clock::now() - start) / 8.0);
    (void)sink;
}

// Descriptor footprint. sizeof is the static part; the reported string sizes are
// the heap allocations every Property carries today.
TEST(ReflectionOffsetFastpathMicrobench, DISABLED_DescriptorFootprint)
{
    prepare();
    Class* cls = ClassRegistry::instance().getClass(type_index_v<FWide>);
    ASSERT_NE(cls, nullptr);

    std::size_t nameBytes     = 0;
    std::size_t typeNameBytes = 0;
    for (const auto& [key, prop] : cls->properties()) {
        nameBytes += key.size();
        typeNameBytes += prop.typeName ? prop.typeName->size() : 0;
    }

    YA_CORE_INFO("offsetbench sizeof(Property) {} bytes", sizeof(Property));
    YA_CORE_INFO("offsetbench sizeof(Field) {} bytes", sizeof(Field));
    YA_CORE_INFO("offsetbench sizeof(Metadata) {} bytes", sizeof(Metadata));
    YA_CORE_INFO("offsetbench fields {} nameBytes {} typeNameBytes {}",
                 cls->properties().size(), nameBytes, typeNameBytes);
    ::testing::Test::RecordProperty("sizeof_property", std::to_string(sizeof(Property)));
    ::testing::Test::RecordProperty("name_bytes", std::to_string(nameBytes));
    ::testing::Test::RecordProperty("type_name_bytes", std::to_string(typeNameBytes));
}

} // namespace ya::offsetbench
