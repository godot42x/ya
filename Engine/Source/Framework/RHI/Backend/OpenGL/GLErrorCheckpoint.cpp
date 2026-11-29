#include "GLErrorCheckpoint.h"

// GLenum, glGetError and the GL declarations are this file's own dependency:
// relying on a unity neighbour to include them first is how a standalone-TU
// build caught the same mistake elsewhere in this backend.
#include "GLProc.h"

#include "Core/Log.h"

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

} // namespace ya::gl
