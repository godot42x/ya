#include "Scene2D/ParticleEmitterComponent.h"

#include <gtest/gtest.h>
#include <limits>

TEST(ParticleEmitterTest, BurstsStayWithinBudgetAndReuseRetiredCapacity)
{
    ya::ParticleEmitterComponent emitter;
    emitter.lifetime = 0.1f;
    emitter.spawnBurst(std::numeric_limits<int32_t>::max());
    EXPECT_EQ(emitter._particles.size(), emitter.kMaxParticles);
    emitter.spawnBurst(100);
    EXPECT_EQ(emitter._particles.size(), emitter.kMaxParticles);
    emitter.update(0.2f);
    EXPECT_TRUE(emitter._particles.empty());
    emitter.spawnBurst(12);
    EXPECT_EQ(emitter._particles.size(), 12u);
}

TEST(ParticleEmitterTest, ExtremeRateCannotOverflowEmissionCount)
{
    ya::ParticleEmitterComponent emitter;
    emitter.rate = std::numeric_limits<float>::max();
    emitter.update(0.01f);
    EXPECT_EQ(emitter._particles.size(), emitter.kMaxParticles);
    EXPECT_GE(emitter._emitCarry, 0.0f);
    EXPECT_LT(emitter._emitCarry, 1.0f);
}

TEST(ParticleEmitterTest, InvalidTimeDoesNotPoisonLiveParticles)
{
    ya::ParticleEmitterComponent emitter;
    emitter.spawnBurst(1);
    const auto before = emitter._particles.front();
    emitter.update(std::numeric_limits<float>::quiet_NaN());
    emitter.update(std::numeric_limits<float>::infinity());
    emitter.update(-1.0f);
    ASSERT_EQ(emitter._particles.size(), 1u);
    EXPECT_EQ(emitter._particles.front().age, before.age);
    EXPECT_EQ(emitter._particles.front().position, before.position);
}

TEST(ParticleEmitterTest, FractionalRateAccumulatesAndParticlesExpire)
{
    ya::ParticleEmitterComponent emitter;
    emitter.rate = 2.0f;
    emitter.lifetime = 2.0f;
    emitter.update(0.25f);
    EXPECT_TRUE(emitter._particles.empty());
    emitter.update(0.25f);
    ASSERT_EQ(emitter._particles.size(), 1u);
    emitter.bEmitting = false;
    emitter.update(2.0f);
    EXPECT_TRUE(emitter._particles.empty());
}
