#include "Render3D/Common/ShadowSettings.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

TEST(ShadowSettingsTest, PcfIsOffByDefault)
{
    const ShadowSettings settings{};
    EXPECT_EQ(settings.filter, static_cast<EShadowFilter::T>(EShadowFilter::Hard));
}

TEST(ShadowSettingsTest, NoPresetRewritesTheFilter)
{
    for (const EShadowQuality::T quality : {EShadowQuality::Off,
                                            EShadowQuality::Low,
                                            EShadowQuality::Medium,
                                            EShadowQuality::High,
                                            EShadowQuality::Ultra}) {
        ShadowSettings settings{};
        settings.filter = EShadowFilter::PCF_High;
        settings.applyQualityPreset(quality);
        EXPECT_EQ(settings.filter, static_cast<EShadowFilter::T>(EShadowFilter::PCF_High)) << "quality=" << quality;
    }
}

TEST(ShadowSettingsTest, ThePresetStillScalesTheMap)
{
    ShadowSettings settings{};
    settings.applyQualityPreset(EShadowQuality::High);
    EXPECT_EQ(settings.resolution, 2048u);
    EXPECT_EQ(settings.directionalCascades, 2u);
    EXPECT_EQ(settings.maxPointLightShadows, 4u);
}

TEST(ShadowSettingsTest, TheFilterIsTheOnlySoftnessInput)
{
    ShadowSettings preset = ShadowSettings::fromQuality(EShadowQuality::Ultra);
    EXPECT_EQ(preset.filter, static_cast<EShadowFilter::T>(EShadowFilter::Hard));
    preset.filter = EShadowFilter::PCF_Low;
    preset.applyQualityPreset(EShadowQuality::Low);
    EXPECT_EQ(preset.filter, static_cast<EShadowFilter::T>(EShadowFilter::PCF_Low));
}

} // namespace
} // namespace ya
