#pragma once

#include "Core/Api.h"

#include <functional>
#include <vector>

namespace ya::reflection
{

class DeferredInitializerQueue
{
  public:
    static YA_CORE_API DeferredInitializerQueue& instance();

    void add(std::function<void()> initFunc)
    {
        _initializers.push_back(std::move(initFunc));
    }
    YA_CORE_API void executeAll();

  private:
    std::vector<std::function<void()>> _initializers;
};

inline void deferStaticInit(std::function<void()> initFunc)
{
    DeferredInitializerQueue::instance().add(std::move(initFunc));
}

/// Makes the reflection registry ready for a reader that is not an engine host.
/// Every YA_REFLECT_BEGIN class enqueues its registration instead of running it
/// at static init, so an offline tool that links the engine still sees an empty
/// registry until something drains the queue. Draining is idempotent and cheap
/// after the first call; hosts drain once while booting.
inline void ensureRegistryReady()
{
    DeferredInitializerQueue::instance().executeAll();
}

} // namespace ya::reflection
