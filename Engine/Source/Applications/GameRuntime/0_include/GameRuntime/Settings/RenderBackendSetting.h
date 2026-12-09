#pragma once

#include "Core/Api.h"
#include "RHI/RenderDefines.h"

namespace ya::render_backend_setting
{

/// The one place a backend is recorded for the NEXT launch, and the one place it is read back.
///
/// A backend change is a restart: the device is created for the backend the host window was built
/// for, and nothing in a running process can retarget that window. So "the backend I chose" and
/// "the backend I am running" are two facts, and this module owns exactly the first one.
///
/// Three call sites, named so a reader never has to guess which is which:
///   - `record()` is the only WRITER (the editor dropdown and the `set_render_api` RPC both call it);
///   - `stored()` is the only READER (the startup path in App::init, and the panel/RPC display);
///   - the key lives here and nowhere else, so there is no second source to drift from.

/// The runtime config document, opened for write at startup.
inline constexpr const char* kConfigDocument = "runtime";
/// The key a chosen backend is recorded under.
inline constexpr const char* kKeyRequested = "render.apiRequested";

/// The backend recorded for the next launch. `None` means nothing was recorded: the next start
/// then takes `--render-api` or this build's default, in that order.
[[nodiscard]] YA_GAME_RUNTIME_API ERenderAPI::T stored();

/// Record `api` for the next launch. Returns false when the value did not survive: a write is
/// only claimed after reading it back, because `ConfigManager::set` reports nothing and a silent
/// failure that still said "recorded" would be the one lie this setting cannot afford.
/// A backend this build does not compile is refused here rather than written and failing later.
YA_GAME_RUNTIME_API bool record(ERenderAPI::T api);

/// The name to store: `vulkan` / `opengl`, matching what `--render-api` accepts. Empty for a
/// backend with no name here, so an unknown value is never written as a guess.
[[nodiscard]] YA_GAME_RUNTIME_API const char* storedName(ERenderAPI::T api);

} // namespace ya::render_backend_setting
