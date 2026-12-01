#pragma once
#include "isoduo/presentation.hpp"
#include "isoduo/result.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace isoduo {
namespace detail { class FontCatalogAccess; }
struct FontFamily {
    std::u16string key;
    std::u16string displayName;
};
struct FontResolution {
    std::u16string requested;
    std::u16string primary;
    bool requestedAvailable = true;
    std::vector<std::u16string> fallback;
};

class FontCatalog {
public:
    const std::vector<FontFamily>& families() const noexcept { return families_; }
    bool contains(std::u16string_view key) const noexcept;
    [[nodiscard]] Query<FontResolution> resolve(const PresentationSettings& settings) const noexcept {
        try { return {Status::ok, {}, resolveImpl(settings)}; }
        catch (...) { return {Status::failed, {}, {}}; }
    }
private:
    friend class detail::FontCatalogAccess;
    FontResolution resolveImpl(const PresentationSettings& settings) const;
    std::vector<FontFamily> families_;
};
// Successful queries point to the immutable process snapshot. Failure to construct the
// snapshot returns failed and permits a later call to try again.
[[nodiscard]] Query<const FontCatalog*> systemFontCatalog() noexcept;
}
