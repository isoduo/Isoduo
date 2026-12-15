#include "appearance_adaptation.hpp"
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace isoduo::detail {
namespace {
// The adaptations of the built-in appearances, made at startup. Neither built-in appearance adapts any component type yet:
// both use each type's base appearance, so what they draw is what it was before the seam.
const std::map<AdaptationKey, const AppearanceAdaptation*>& builtinAdaptations() {
    static const std::map<AdaptationKey, const AppearanceAdaptation*> registry;
    return registry;
}
// Test registrations belong to the thread owning their UI, as test component types do.
std::map<AdaptationKey, const AppearanceAdaptation*>& testAdaptations() {
    thread_local std::map<AdaptationKey, const AppearanceAdaptation*> registry;
    return registry;
}
}
const AppearanceAdaptation* findAppearanceAdaptation(const Appearance& appearance, ComponentKind kind) {
    const AdaptationKey key{&appearance, kind};
    if (const auto test = testAdaptations().find(key); test != testAdaptations().end()) return test->second;
    const auto builtin = builtinAdaptations().find(key);
    return builtin == builtinAdaptations().end() ? nullptr : builtin->second;
}
ScopedAppearanceAdaptation::ScopedAppearanceAdaptation(const Appearance& appearance, ComponentKind kind,
                                                       const AppearanceAdaptation& adaptation)
    : registry_(testAdaptations()), key_(&appearance, kind) {
    if (!registry_.emplace(key_, &adaptation).second) throw std::invalid_argument("Appearance adaptation already registered");
}
ScopedAppearanceAdaptation::~ScopedAppearanceAdaptation() { registry_.erase(key_); }
void failAdaptation(std::string_view component, std::string_view what) {
    throw std::logic_error("Appearance adaptation of " + std::string(component) + ": " + std::string(what));
}
bool containsRect(Rect outer, Rect inner) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}
}
