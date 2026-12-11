// BoundArg either borrows the caller's MetaValue storage or owns a converted value. An owned value
// must be read through `owned` (view stays null): the wrappers build their BoundArg tuple by moving
// the prvalue returned from bindArg, so a view pointing at the source's own owned would dangle.

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/Reflection.h"

#include <reflects-core/lib.h>

#include <gtest/gtest.h>

#include <array>
#include <tuple>

namespace ya::bound_arg_test
{

struct FBoundArgProbe
{
    YA_REFLECT_BEGIN(FBoundArgProbe)
    YA_REFLECT_METHOD(takeNarrow, .tooltip("Returns its narrowed argument."))
    YA_REFLECT_END()

    int32_t takeNarrow(int32_t value) const { return value; }
};

} // namespace ya::bound_arg_test

namespace ya
{
namespace
{

using bound_arg_test::FBoundArgProbe;

TEST(ReflectionBoundArgTest, AConvertedArgumentOwnsItsValueWithoutSelfAliasingTheView)
{
    refl::MetaValue         arg   = refl::MetaValue::make(int64_t{20});
    refl::BoundArg<int32_t> bound = refl::bindArg<int32_t>(arg);

    ASSERT_TRUE(bound.owned.has_value());
    EXPECT_EQ(bound.view, nullptr) << "view must only borrow the caller's storage";
    EXPECT_EQ(bound.get(), 20);
}

TEST(ReflectionBoundArgTest, AConvertedArgumentSurvivesTheTupleMove)
{
    refl::MetaValue arg = refl::MetaValue::make(int64_t{20});
    std::tuple<refl::BoundArg<int32_t>> bound{refl::bindArg<int32_t>(arg)};

    EXPECT_EQ(std::get<0>(bound).get(), 20);
}

TEST(ReflectionBoundArgTest, ABorrowedArgumentStillPointsAtTheCaller)
{
    refl::MetaValue         arg   = refl::MetaValue::make(int32_t{7});
    refl::BoundArg<int32_t> bound = refl::bindArg<int32_t>(arg);

    const int32_t* view = bound.view;
    EXPECT_EQ(view, arg.tryGet<int32_t>());
    EXPECT_EQ(bound.get(), 7);
}

TEST(ReflectionBoundArgTest, AReflectedWrapperNarrowsTheArgumentThroughTheOwnedValue)
{
    FBoundArgProbe::__ensure_reflection_registered();
    reflection::DeferredInitializerQueue::instance().executeAll();

    Class* cls = ClassRegistry::instance().getClass(type_index_v<FBoundArgProbe>);
    ASSERT_NE(cls, nullptr);
    const auto found = cls->functions().find("takeNarrow");
    ASSERT_NE(found, cls->functions().end());
    const Function& function = found->second;
    ASSERT_NE(function.invoker, nullptr);

    std::array<refl::MetaValue, 1> args{refl::MetaValue::make(int64_t{20})};
    FBoundArgProbe                 probe;
    const refl::MetaValue          result =
        function.invoker(&probe, std::span<refl::MetaValue>(args.data(), args.size()));
    const int32_t* value = result.tryGet<int32_t>();
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, 20);
}

} // namespace
} // namespace ya
