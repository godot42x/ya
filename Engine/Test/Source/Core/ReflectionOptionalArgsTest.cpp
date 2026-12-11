// `.optional(n)` declares omittable trailing parameters. The strict invoker keeps exact-count
// semantics for C++ callers; optionalInvoker takes the supplied count and value-initializes the
// missing tail (T{} / nullptr).

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/MetadataSupport.h"
#include "Core/Reflection/Reflection.h"

#include <reflects-core/lib.h>

#include <gtest/gtest.h>

#include <array>
#include <stdexcept>

namespace ya::optional_args_test
{

struct FOptionalArgsProbe
{
    YA_REFLECT_BEGIN(FOptionalArgsProbe)
    YA_REFLECT_METHOD(offset, .tooltip("Adds an optional extra.").optional(1))
    YA_REFLECT_END()

    int32_t offset(int32_t value, int32_t extra) const { return value + extra; }
};

} // namespace ya::optional_args_test

namespace ya
{
namespace
{

TEST(ReflectionOptionalArgsTest, TheCountIsValidatedAgainstTheSignature)
{
    Metadata meta;
    EXPECT_EQ(::detail::checkedOptionalTail(meta, 2), 0u);

    meta.set(refl::kOptionalTailMeta, 1);
    EXPECT_EQ(::detail::checkedOptionalTail(meta, 2), 1u);

    meta.set(refl::kOptionalTailMeta, 0);
    EXPECT_EQ(::detail::checkedOptionalTail(meta, 2), 0u) << "zero installs no optional path";

    meta.set(refl::kOptionalTailMeta, 3);
    EXPECT_THROW(::detail::checkedOptionalTail(meta, 2), std::runtime_error);
}

TEST(ReflectionOptionalArgsTest, TheStrictInvokerStillRequiresEveryArgument)
{
    optional_args_test::FOptionalArgsProbe::__ensure_reflection_registered();
    reflection::DeferredInitializerQueue::instance().executeAll();

    Class* cls = ClassRegistry::instance().getClass(type_index_v<optional_args_test::FOptionalArgsProbe>);
    ASSERT_NE(cls, nullptr);
    const Function& function = cls->functions().at("offset");
    EXPECT_EQ(function.optionalTail, 1u);
    EXPECT_TRUE(function.hasOptionalTail());

    optional_args_test::FOptionalArgsProbe probe;
    std::array<refl::MetaValue, 1>         one{refl::MetaValue::make(int64_t{5})};
    EXPECT_THROW(function.invoker(&probe, std::span<refl::MetaValue>(one.data(), one.size())),
                 std::runtime_error)
        << "C++ reflection callers keep supplying the full signature";
}

TEST(ReflectionOptionalArgsTest, TheOptionalInvokerFillsTheMissingTail)
{
    optional_args_test::FOptionalArgsProbe::__ensure_reflection_registered();
    reflection::DeferredInitializerQueue::instance().executeAll();

    Class* cls = ClassRegistry::instance().getClass(type_index_v<optional_args_test::FOptionalArgsProbe>);
    ASSERT_NE(cls, nullptr);
    const Function& function = cls->functions().at("offset");
    ASSERT_TRUE(function.hasOptionalTail());

    optional_args_test::FOptionalArgsProbe probe;
    std::array<refl::MetaValue, 1>         one{refl::MetaValue::make(int64_t{5})};
    const refl::MetaValue shortResult =
        function.optionalInvoker(&probe, std::span<refl::MetaValue>(one.data(), one.size()), one.size());
    const int32_t* shortValue = shortResult.tryGet<int32_t>();
    ASSERT_NE(shortValue, nullptr);
    EXPECT_EQ(*shortValue, 5) << "the missing int tail defaults to 0";

    std::array<refl::MetaValue, 2> full{refl::MetaValue::make(int64_t{5}),
                                       refl::MetaValue::make(int64_t{3})};
    const refl::MetaValue fullResult =
        function.optionalInvoker(&probe, std::span<refl::MetaValue>(full.data(), full.size()), full.size());
    const int32_t* fullValue = fullResult.tryGet<int32_t>();
    ASSERT_NE(fullValue, nullptr);
    EXPECT_EQ(*fullValue, 8);
}

} // namespace
} // namespace ya
