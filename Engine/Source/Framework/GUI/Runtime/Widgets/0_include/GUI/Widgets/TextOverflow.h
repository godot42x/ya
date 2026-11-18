#pragma once

#include <memory>
#include <string>

namespace ya
{

struct Font;

/// How a single line of text that does not fit its arranged rect is painted.
///
/// c Clip is what the whole repo has always done (the glyphs run past the rect and the
/// surrounding clip cuts them), so it stays the default: adding the policy must not move a
/// single pixel of an existing screen. c Ellipsis trims the PAINTED string and appends one
/// ellipsis, so a value that does not fit reads as "there is more" instead of as a value that
/// happens to end mid-word. It never changes the string a widget holds: an editor field still
/// reports and commits its full text.
enum class ETextOverflow : unsigned char
{
    Clip,
    Ellipsis,
};

/// Fit `text` into `maxWidth` measured pixels, cutting on UTF-8 boundaries and appending
/// U+2026 when it has to be shortened. Returns `text` unchanged when it already fits (so an
/// ellipsis request on a short value is pixel-identical to Clip), and when the font or the
/// width is unavailable. Presentation helper only: no caller may write the result back.
[[nodiscard]] std::string ellipsizeText(const std::string&          text,
                                        const std::shared_ptr<Font>& font,
                                        float                       maxWidth);

} // namespace ya
