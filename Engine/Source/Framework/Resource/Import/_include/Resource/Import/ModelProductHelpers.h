#pragma once

#include "Core/Api.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ya::model_products
{

/// The one image-format sniff the model importers share. Returns an empty string
/// for a format neither importer can write as an image-v1 product.
inline std::string imageMimeFromBytes(const std::vector<unsigned char>& bytes)
{
    if (bytes.size() >= 8 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
        return "image/png";
    }
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return "image/jpeg";
    }
    return {};
}

/// A subasset label is a single path segment: keep the mount/path grammar out of
/// it by folding the separators the label syntax reserves.
inline std::string sanitizeName(std::string name)
{
    for (char& ch : name) {
        if (ch == '/' || ch == '#' || ch == '~') {
            ch = '_';
        }
    }
    return name;
}

/// Deterministic prefab node id: the slash-joined path from the scene root.
inline std::string nodeId(const std::string& parent, const std::string& name)
{
    return parent.empty() ? name : parent + "/" + name;
}

/// Allocates unique Kind/Name labels. An unnamed entry becomes a tilde-index;
/// a repeated name gets a tilde-number suffix so two subassets never collide.
class FSubassetLabeler
{
  private:
    std::map<std::string, int> _counts;

  public:
    std::string make(const std::string& kind, std::string name, int index)
    {
        name = sanitizeName(std::move(name));
        if (name.empty()) {
            name = "~" + std::to_string(index);
        }
        const std::string base  = kind + "/" + name;
        int&              count = _counts[base];
        ++count;
        return count == 1 ? base : base + "~" + std::to_string(count);
    }
};

} // namespace ya::model_products
