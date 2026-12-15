#pragma once
// What an appearance needs to register an appearance adaptation (appearance_adaptation.hpp). It is header only, like
// BuiltinAppearanceRegistration: the appearance libraries register their adaptations without linking the core.
#include "isoduo/appearance.hpp"
#include "isoduo/core.hpp"

namespace isoduo::detail {
// The base of every adaptation class. Registered adaptations are not owned by the registry.
class AppearanceAdaptation {
public:
    virtual ~AppearanceAdaptation() = default;
};

struct BuiltinAdaptationRegistration;
inline const BuiltinAdaptationRegistration* newestBuiltinAdaptation = nullptr;  // each links the one before it
// The adaptation a built-in appearance brings for one component type, registered at startup. The appearance and the
// adaptation must outlive every UI: each has static storage in the appearance's library.
struct BuiltinAdaptationRegistration {
    template <class Adaptation>
    BuiltinAdaptationRegistration(const Appearance& skin, const Adaptation& adapted) noexcept
        : appearance(skin), kind(Adaptation::componentKind), adaptation(adapted), next(newestBuiltinAdaptation) { newestBuiltinAdaptation = this; }
    BuiltinAdaptationRegistration(const BuiltinAdaptationRegistration&) = delete;
    BuiltinAdaptationRegistration& operator=(const BuiltinAdaptationRegistration&) = delete;
    const Appearance& appearance;
    const ComponentKind kind;
    const AppearanceAdaptation& adaptation;
    const BuiltinAdaptationRegistration* const next;
};
}
