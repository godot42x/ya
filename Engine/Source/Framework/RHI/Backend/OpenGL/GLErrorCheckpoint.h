#pragma once

#include <string_view>

namespace ya::gl
{

/// Drains the GL error queue at the call that owned the work, naming that call.
///
/// GL hands an error to whoever calls glGetError() next, not to the call that
/// raised it, so an upload bug surfaces somewhere unrelated: an ambient cube read
/// bytes out of a too-small staging buffer and the error was reported against a
/// GUI icon's mip generation hundreds of lines later, which is where the
/// investigation started. Anything that was *already* pending is reported here
/// first, explicitly, so the call under inspection can never inherit stale blame.
///
/// The dedup registry is ONE object for the process (it lives in the .cpp, not in
/// this header): a function-local static in an inline function would also be one
/// object, but keeping it out of the header makes that a stated property rather
/// than something a reader has to know about the standard.
///
/// It is bounded: a long run with per-image labels would otherwise grow
/// diagnostic state forever. Past the cap the checkpoint keeps suppressing known
/// repeats but stops recording new signatures, and says so once -- a diagnostic
/// must not become a leak.
///
/// Cost when clean: one glGetError() per checkpoint.
void checkpointGLErrors(const char* site,
                        const char* phase,
                        std::string_view imageLabel,
                        std::string_view detail);

/// Whether the per-call-site error probe is on. Off by default; `YA_GL_ERROR_PROBE=1`
/// turns it on for a run where the question is "which call left this error".
bool errorProbeEnabled();

/// Drains the queue and names the site when the probe is on, saying nothing otherwise.
///
/// The checkpoint above can only report that an error was *already* pending when some
/// later call looked at the queue; this says where it happened, which is the part that
/// stops a pending report from becoming a hunt. Place it after the calls whose failure
/// would otherwise be inherited by the next checkpoint, and before anything that
/// deliberately drains the queue (a silent drain hides its source just as well).
void probeGLErrors(const char* site);

} // namespace ya::gl

/// Opt-in: a no-op unless YA_GL_ERROR_PROBE is set, so it can sit on hot paths.
#define YA_GL_PROBE(site) ::ya::gl::probeGLErrors(site)
