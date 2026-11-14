#include "Core/Common/AssetDependencyProducer.h"

#include <mutex>
#include <unordered_map>
#include <utility>

namespace ya
{

namespace
{

using Registry = std::unordered_map<std::string, AssetDependencyProducerHandler>;

// Function-local static: one process-wide table regardless of who reaches it
// first (a format module registers at static init, a scan reads later).
Registry& producers()
{
    static Registry registry;
    return registry;
}

std::mutex& producersMutex()
{
    static std::mutex mutex;
    return mutex;
}

// A suffix names a format, so matching folds case; the referrer path itself is
// never rewritten. Deliberately ASCII-only: suffixes are ASCII format names, and
// locale-sensitive folding would make a registration depend on the machine.
char asciiFold(char ch)
{
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
}

std::string foldedSuffix(std::string_view suffix)
{
    std::string folded(suffix);
    for (char& ch : folded) {
        ch = asciiFold(ch);
    }
    return folded;
}

bool endsWithFoldedSuffix(std::string_view text, std::string_view suffix)
{
    if (suffix.size() > text.size()) {
        return false;
    }
    const std::size_t offset = text.size() - suffix.size();
    for (std::size_t index = 0; index < suffix.size(); ++index) {
        if (asciiFold(text[offset + index]) != suffix[index]) {
            return false;
        }
    }
    return true;
}

} // namespace

AssetDependencyProducerError::AssetDependencyProducerError(EAssetDependencyProducerError errorCode,
                                                          std::string                   suffixText)
    : std::runtime_error([errorCode, &suffixText]() {
          switch (errorCode) {
              case EAssetDependencyProducerError::EmptySuffix: {
                  return std::string("registerAssetDependencyProducer: empty suffix");
              }
              case EAssetDependencyProducerError::NullHandler: {
                  return std::string("registerAssetDependencyProducer: empty handler for '") + suffixText + "'";
              }
              case EAssetDependencyProducerError::DuplicateSuffix: {
                  return std::string("registerAssetDependencyProducer: duplicate suffix '") + suffixText + "'";
              }
          }
          return std::string("registerAssetDependencyProducer: invalid declaration");
      }())
    , code(errorCode)
    , suffix(std::move(suffixText))
{
}

void registerAssetDependencyProducer(std::string suffix, AssetDependencyProducerHandler handler)
{
    if (suffix.empty()) {
        throw AssetDependencyProducerError(EAssetDependencyProducerError::EmptySuffix, std::move(suffix));
    }
    if (!handler) {
        throw AssetDependencyProducerError(EAssetDependencyProducerError::NullHandler, std::move(suffix));
    }

    const std::string key = foldedSuffix(suffix);
    const std::lock_guard lock(producersMutex());
    if (!producers().emplace(key, std::move(handler)).second) {
        throw AssetDependencyProducerError(EAssetDependencyProducerError::DuplicateSuffix, std::move(suffix));
    }
}

bool hasAssetDependencyProducer(std::string_view referrerPath)
{
    const std::lock_guard lock(producersMutex());
    for (const auto& [suffix, handler] : producers()) {
        if (endsWithFoldedSuffix(referrerPath, suffix)) {
            return true;
        }
    }
    return false;
}

std::string assetDependencyProducerSuffix(std::string_view referrerPath)
{
    const std::lock_guard lock(producersMutex());
    std::string best;
    for (const auto& [suffix, handler] : producers()) {
        if (suffix.size() > best.size() && endsWithFoldedSuffix(referrerPath, suffix)) {
            best = suffix;
        }
    }
    return best;
}

std::optional<AssetDependencyProducerResult> produceAssetDependencies(const AssetDependencyProducerInput& input)
{
    AssetDependencyProducerHandler dispatch;
    {
        const std::lock_guard lock(producersMutex());
        std::size_t           longest = 0;
        for (const auto& [suffix, candidate] : producers()) {
            // Longest match wins; equal-length suffixes cannot both match unless
            // they are the same string, which duplicates already reject.
            if (suffix.size() >= longest && endsWithFoldedSuffix(input.path, suffix)) {
                dispatch = candidate;
                longest  = suffix.size();
            }
        }
    }
    if (!dispatch) {
        return std::nullopt;
    }
    return dispatch(input);
}

} // namespace ya
