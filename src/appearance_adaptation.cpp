#include "appearance_adaptation.hpp"
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace isoduo::detail {
namespace {
// Test registrations belong to the thread owning their UI, as test component types do.
std::map<AdaptationKey, const AppearanceAdaptation*>& testAdaptations() {
    thread_local std::map<AdaptationKey, const AppearanceAdaptation*> registry;
    return registry;
}
}
const AppearanceAdaptation* findAppearanceAdaptation(const Appearance& appearance, ComponentKind kind) {
    const AdaptationKey key{&appearance, kind};
    if (const auto test = testAdaptations().find(key); test != testAdaptations().end()) return test->second;
    // The built-in appearances register their adaptations at startup (adaptation_registration.hpp).
    for (const auto* builtin = newestBuiltinAdaptation; builtin; builtin = builtin->next)
        if (&builtin->appearance == &appearance && builtin->kind == kind) return &builtin->adaptation;
    return nullptr;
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
void checkMessageLines(const ComponentLayout& layout, const ComponentSnapshot& semantics, std::string_view component) {
    const auto& p = layout.placement;
    if (p.errorLines.empty() == (semantics.invalid && !semantics.error.empty()))
        failAdaptation(component, "the error is missing or extra");
    if (p.descriptionLines.empty() == (semantics.sourceConflict && !layout.presentation().conflictSuffix.empty()))
        failAdaptation(component, "the description is missing or extra");
}
}
