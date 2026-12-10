// OsEventPump::wait answers "did this call block?", not "did an event arrive?".
// AppKernel sleeps on its own when the answer is false, so a timeout reported as
// false made every scheduled idle wake take twice its interval.

#include "Core/Os/OsEvent.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

namespace ya
{

TEST(OsEventWaitTest, TimeoutOnAnEmptyQueueCountsAsBlocked)
{
    const bool bOwnsEventQueue = SDL_WasInit(SDL_INIT_EVENTS) == 0;
    if (bOwnsEventQueue) {
        ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS)) << SDL_GetError();
    }
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

    EXPECT_TRUE(OsEventPump::wait(0.02f)) << "the call slept until its timeout; false makes AppKernel sleep again";

    if (bOwnsEventQueue) {
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
        EXPECT_FALSE(OsEventPump::wait(0.02f)) << "without an event queue there is nothing to block on";
    }
}

} // namespace ya
