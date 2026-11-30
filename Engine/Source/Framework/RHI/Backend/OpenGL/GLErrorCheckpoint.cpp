#include "GLErrorCheckpoint.h"

// GLenum, glGetError and the GL declarations are this file's own dependency:
// relying on a unity neighbour to include them first is how a standalone-TU
// build caught the same mistake elsewhere in this backend.
#include "GLProc.h"

#include "Core/Log.h"

#include <array>
#include <cstdlib>
#include <format>
#include <mutex>
#include <set>
#include <string>

namespace ya::gl
{
namespace
{

/// The process-wide registry, and the lock that makes it safe: GL recording is
/// single-threaded today, but this object outlives any one recording, so
/// "single-threaded" is a property of the caller, not of the data.
std::mutex& registryMutex()
{
    static std::mutex mutex;
    return mutex;
}

/// Bounded on purpose: a signature includes the image label, and a runtime that
/// uploads per-frame images would add one entry per image for the life of the
/// process. The cap is far above any real distinct-cause count.
constexpr std::size_t kMaxRecordedSignatures = 512;

std::set<std::string, std::less<>>& registry()
{
    static std::set<std::string, std::less<>> signatures;
    return signatures;
}

bool& registryOverflowed()
{
    static bool overflowed = false;
    return overflowed;
}

} // namespace

void checkpointGLErrors(const char* site,
                        const char* phase,
                        std::string_view imageLabel,
                        std::string_view detail)
{
    for (GLenum error; (error = glGetError()) != GL_NO_ERROR;) {
        const std::string signature = std::format("{}|{}|{}|{}", site, phase, imageLabel, static_cast<int>(error));

        bool bNewSignature   = false;
        bool bReportOverflow = false;
        {
            const std::lock_guard<std::mutex> lock(registryMutex());
            auto&                             signatures = registry();
            if (signatures.size() < kMaxRecordedSignatures) {
                bNewSignature = signatures.insert(signature).second;
            }
            else {
                // The set is full: keep suppression working for what it already
                // knows, and say once that it stopped learning. Dropping the
                // diagnostic entirely would be the silent-failure pattern this
                // checkpoint exists to remove.
                bNewSignature       = !signatures.contains(signature);
                bReportOverflow     = !registryOverflowed();
                registryOverflowed() = true;
            }
        }
        if (!bNewSignature) {
            continue;
        }
        if (bReportOverflow) {
            YA_CORE_WARN("[GL] error checkpoint recorded {} distinct GL errors; further distinct causes will not be "
                         "deduplicated (the registry is bounded so a long run cannot grow it without limit)",
                         static_cast<int>(kMaxRecordedSignatures));
        }
        YA_CORE_ERROR("GL error {} {} image '{}' (site '{}'): {}",
                      static_cast<int>(error),
                      phase,
                      imageLabel,
                      site,
                      detail);
    }
}

bool errorProbeEnabled()
{
    // Read once: a per-call getenv would put a string compare on every upload, and the
    // probe is meant to be cheap enough to leave compiled in.
    static const bool enabled = []() -> bool
    {
        const char* value = std::getenv("YA_GL_ERROR_PROBE");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    return enabled;
}

void probeGLErrors(const char* site)
{
    if (!errorProbeEnabled()) {
        return;
    }

    // The trail matters as much as the site: an error is seen by the probe *after*
    // the call that raised it, so the sites recorded since the last clean probe are
    // the suspects, in order. Only the last few are kept, and only for the first
    // error, which is the one that explains the rest.
    constexpr std::size_t               kTrailLength = 32;
    static std::array<const char*, kTrailLength> trail{};
    static std::size_t                  trailCount = 0;
    static bool                         reportedFirst = false;

    for (GLenum error; (error = glGetError()) != GL_NO_ERROR;) {
        if (!reportedFirst) {
            reportedFirst = true;
            YA_CORE_ERROR("[GL] probe: first error {} (0x{:x}) left by '{}'", static_cast<int>(error),
                          static_cast<unsigned>(error), site);
            const std::size_t begin = trailCount > kTrailLength ? trailCount - kTrailLength : 0;
            for (std::size_t index = begin; index < trailCount; ++index) {
                YA_CORE_ERROR("[GL] probe:   trail[{}] = '{}'", index - begin, trail[index % kTrailLength]);
            }
        }
        else {
            YA_CORE_WARN("[GL] probe: error {} (0x{:x}) still in the queue at '{}'", static_cast<int>(error),
                         static_cast<unsigned>(error), site);
        }
    }

    if (!reportedFirst) {
        trail[trailCount % kTrailLength] = site;
        ++trailCount;
    }
}

} // namespace ya::gl
