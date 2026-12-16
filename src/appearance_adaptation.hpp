#pragma once
// The appearance-adaptation seam (ADR 0023): how an appearance arranges and draws the functional roles of one component
// type. It is internal to the framework: no public header names it, and only the built-in appearances and tests use it.
//
// A component type exposes functional roles and an adaptation decides where each role goes and how it looks. The roles of a
// radio group are its group label, its options (one per option: the press, focus, hover and selection of an option hang
// on it), the text of each option, its error and its description. The indicator (the circle) carries no function and is not
// a role: the adaptation draws it from the option's selection state, or draws a tick, or nothing. A checkbox's roles are
// its label text, its checkable area (the whole command box: press, focus, hover and the checked state hang on it), its
// error and its description; its box is a decoration like the radio circle. The roles of a text field and what its
// adaptation is asked are in text_field_adaptation.hpp.
//
// The framework finds the adaptation by appearance and component type (findAppearanceAdaptation). A type with no adaptation
// for the appearance in force uses its own base appearance, the arranging and drawing the type had before the seam existed.
// Keyboard, selection rules and accessibility stay in the ComponentType, never in an adaptation. The framework also draws
// what an adaptation cannot leave out, and checks what an adaptation hands back (a role missing, an option outside the
// component). A failed check is an internal framework error (ADR 0022): the adaptation is framework code today.
//
// Another component type joins by declaring its own adaptation class, next to RadioGroupAdaptation or in its own header (it
// names its `componentKind` and the questions it asks), and looking it up the same way. An adaptation that a built-in
// appearance brings has its own header, which the appearance libraries include (adaptation_registration.hpp).
#include "adaptation_registration.hpp"
#include "component_type.hpp"
#include <map>
#include <string_view>
#include <utility>

namespace isoduo::detail {
// The adaptation of a radio group. The framework asks for the arrangement, then for the parts in this order: the group label,
// each option (after it drew the option's focus ring and hover) and the messages under the group. The ComponentType's own
// arrange and paint (components/radio_group.cpp) call it and check what it answers.
class RadioGroupAdaptation : public AppearanceAdaptation {
public:
    static constexpr ComponentKind componentKind = ComponentKind::radioGroup;
    // Fills the placement the same way the type's arrange does: bounds, lines (the group label first, then the text of each
    // option), options (the area of each option), descriptionLines and errorLines. `semantics` is the group as it is now.
    virtual void arrange(ComponentLayout& layout, const ComponentSnapshot& semantics) const = 0;
    virtual void paintLabel(ComponentPaint& paint) const = 0;
    // The indicator and the text of item `item`. The item's focus ring and hover are already drawn under it.
    virtual void paintItem(ComponentPaint& paint, std::size_t item) const = 0;
    virtual void paintMessages(ComponentPaint& paint) const = 0;
};
// The radio group's base appearance: used when the appearance in force has no adaptation for it.
const RadioGroupAdaptation& baseRadioGroupAdaptation();

// The adaptation of a checkbox. The framework asks for the arrangement, then for the parts in this order: the label text,
// the messages under the box, and the box itself (the order the base appearance has always painted them in). It draws the
// frame, the focus ring and the hover around the checkable area before them, which an adaptation cannot leave out.
class CheckboxAdaptation : public AppearanceAdaptation {
public:
    static constexpr ComponentKind componentKind = ComponentKind::checkbox;
    // Fills the placement the same way the type's arrange does: bounds (the checkable area, with the messages below it),
    // lines (the label text), descriptionLines and errorLines. `semantics` is the checkbox as it is now.
    virtual void arrange(ComponentLayout& layout, const ComponentSnapshot& semantics) const = 0;
    virtual void paintLabel(ComponentPaint& paint) const = 0;
    virtual void paintMessages(ComponentPaint& paint) const = 0;
    // The box itself, a decoration drawn from the checked state. The frame, focus ring and hover are already drawn.
    virtual void paintBox(ComponentPaint& paint) const = 0;
};
// The checkbox's base appearance: used when the appearance in force has no adaptation for it.
const CheckboxAdaptation& baseCheckboxAdaptation();

// The adaptation registered for the appearance and the component type; null when there is none. A test registration (see
// ScopedAppearanceAdaptation) comes before a built-in one.
const AppearanceAdaptation* findAppearanceAdaptation(const Appearance& appearance, ComponentKind kind);
template <class Adaptation> const Adaptation* appearanceAdaptation(const Appearance& appearance) {
    return static_cast<const Adaptation*>(findAppearanceAdaptation(appearance, Adaptation::componentKind));
}
// The adaptation registered for the appearance and the component type, or `base` when the appearance has none.
template <class Adaptation>
const Adaptation& adaptationOr(const Appearance& appearance, const Adaptation& base) {
    if (const auto* found = appearanceAdaptation<Adaptation>(appearance)) return *found;
    return base;
}

// What an adaptation is registered under: the appearance object and the component type.
using AdaptationKey = std::pair<const Appearance*, ComponentKind>;

// Temporary registration of a test appearance's adaptation, like ScopedComponentType: the adaptation applies to that
// appearance object (the one whose address is given) until this goes out of scope. Registrations belong to the thread owning
// their UI, so its lifetime must encompass every UI that uses it, on the UI thread.
class ScopedAppearanceAdaptation {
public:
    template <class Adaptation>
    ScopedAppearanceAdaptation(const Appearance& appearance, const Adaptation& adaptation)
        : ScopedAppearanceAdaptation(appearance, Adaptation::componentKind, adaptation) {}
    ~ScopedAppearanceAdaptation();
    ScopedAppearanceAdaptation(const ScopedAppearanceAdaptation&) = delete;
    ScopedAppearanceAdaptation& operator=(const ScopedAppearanceAdaptation&) = delete;
private:
    ScopedAppearanceAdaptation(const Appearance& appearance, ComponentKind kind, const AppearanceAdaptation& adaptation);
    std::map<AdaptationKey, const AppearanceAdaptation*>& registry_;
    AdaptationKey key_;
};

// An internal framework error: an adaptation answered something the framework cannot use. Throws std::logic_error naming
// what is wrong; the boundary of the call that arranged or drew the component stops the UI environment (ADR 0022).
[[noreturn]] void failAdaptation(std::string_view component, std::string_view what);
// Whether `inner` lies inside `outer`.
bool containsRect(Rect outer, Rect inner);
// Checks that an arrangement carries an error's lines while the component is invalid with a message, and a
// description's lines while its source has moved on. An internal framework error (ADR 0022) otherwise.
void checkMessageLines(const ComponentLayout& layout, const ComponentSnapshot& semantics, std::string_view component);
}
