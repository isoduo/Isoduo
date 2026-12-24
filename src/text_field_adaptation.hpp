#pragma once
// The text field's appearance adaptation (ADR 0023; appearance_adaptation.hpp describes the seam). Its functional roles
// are the label, the editor, the description and the error. The editor belongs to the functional core (ADR 0003): an
// adaptation decides its area only, and the type keeps the text, caret, selection, hit testing and input-method
// composition inside it. The box of the field is decoration with one duty: the focus ring and hover are drawn on it.
//
// Both official appearances bring an adaptation. An appearance without one uses the base appearance, which arranges the
// field with the public Appearance::onArrangeTextField. That hook stays until the adaptation interface is made public.
#include "adaptation_registration.hpp"

namespace isoduo::detail {
class ComponentPaint;

// How a text field is drawn around its editor. The framework calls these in this order. A field that shows its focus
// ring gets the ring in place of paintSurface and paintIndicator.
class TextFieldDrawing {
public:
    virtual ~TextFieldDrawing() = default;
    virtual void paintSurface(ComponentPaint& paint) const = 0;    // the box: its fill, and the edge of an outlined one
    virtual void paintIndicator(ComponentPaint& paint) const = 0;  // what lies over the hover: the line of an underlined one
    virtual void paintLabel(ComponentPaint& paint) const = 0;
    virtual void paintMessages(ComponentPaint& paint) const = 0;   // the description and the error
};

class TextFieldAdaptation : public AppearanceAdaptation {
public:
    static constexpr ComponentKind componentKind = ComponentKind::textField;
    // The areas of the roles and of the box, relative to the text field, from the heights the roles need (0: the role is
    // absent). The framework asks twice: with one line each to learn the widths text wraps to, then with what it measured.
    // It adds the focus ring's room to the second answer.
    virtual TextFieldLayout arrange(int width, const TextFieldHeights& text, float scale, Density density) const = 0;
    // null: the base appearance's drawing, which draws the box as TextFieldLayout::underline says.
    virtual const TextFieldDrawing* drawing() const { return nullptr; }
};
}
