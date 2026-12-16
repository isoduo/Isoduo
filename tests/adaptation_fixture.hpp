#pragma once
// Shared checks and fixtures for the appearance-adaptation suites (CODING_STANDARDS: a property asserted through more
// than one test seam uses one shared predicate; duplicated test fixtures have one definition).
#include "check.hpp"
#include "isoduo/appearance.hpp"
#include <string_view>

namespace test {
// An adaptation answered something the framework cannot use: the arrangement reports failed and the UI records an
// internal framework error (ADR 0022).
inline void expectInternalAdaptationError(const isoduo::Ui& ui, const isoduo::Frame& frame) {
    check(frame.result.status == isoduo::Status::failed, "A failed check fails the arrangement");
    check(ui.stopReason() && ui.stopReason()->kind == isoduo::StopReasonKind::internalError, "The failure is an internal framework error");
}

// The web appearance's sizes, words and colors under another identity: the only difference between it and the web
// appearance is the adaptation registered for it. `hookCalls` counts the calls of the public text field hook.
struct Look : isoduo::Appearance {
    const isoduo::Appearance& base = isoduo::webAppearance();
    isoduo::ComponentPresentation presentation = test::requireValue(base.componentPresentation());
    mutable int hookCalls = 0;
    explicit Look(std::string_view appearanceName) : appearanceName_(appearanceName) {}
    std::string_view onName() const override { return appearanceName_; }
    isoduo::Palette onPalette() const override { return test::requireValue(base.palette()); }
    int onRadius() const override { return test::requireValue(base.radius()); }
    isoduo::TextFieldLayout onArrangeTextField(int w, const isoduo::TextFieldHeights& text, float scale) const override {
        ++hookCalls;
        return test::requireValue(base.arrangeTextField(w, text, scale));
    }
    int onButtonHeight(int line, float scale) const override { return test::requireValue(base.buttonHeight(line, scale)); }
    int onButtonPadding(float scale) const override { return test::requireValue(base.buttonPadding(scale)); }
    const isoduo::ComponentPresentation* onComponentPresentation() const override { return &presentation; }
    std::optional<isoduo::ComponentPresentation> onComponentPresentation(isoduo::Density density) const override {
        return test::requireValue(base.componentPresentation(density));
    }
private:
    std::string_view appearanceName_;
};
}
