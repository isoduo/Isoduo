// The slider component type module (module.hpp says what a module holds). It also defines the UiState entry points the
// hosts and the engine use for a slider: the pointer drag and the thumb's slide (#75).
#include "module.hpp"
#include "../field_connection.hpp"
#include <cmath>

namespace isoduo {
namespace detail {
namespace {
int snapSlider(SliderRange range, int input) {
    const long long lo = range.minimum, hi = range.maximum, step = range.step;
    const long long value = std::clamp<long long>(input, lo, hi);
    const long long lower = lo + ((value - lo) / step) * step;
    const long long upper = std::min(hi, lower + step);
    return static_cast<int>(value - lower < upper - value ? lower : upper);
}
double sliderShare(const SliderRange& range, int value) {
    return (static_cast<double>(value) - range.minimum) / (static_cast<double>(range.maximum) - range.minimum);
}
// Pointer movement up to this many device-independent pixels from the press still counts as a click, not a drag.
constexpr double sliderDragThresholdDip = 4;
// The thumb's place on a track as a share of it: the pointer x clamped to the track's ends.
double trackShare(double x, double origin, double width) { return std::clamp((x - origin) / width, 0.0, 1.0); }
}
std::u16string_view FieldPolicy<SliderHandle>::refusal(int value) const {
    return snapSlider(range, value) == value ? std::u16string_view() : u"Source value is outside the slider's valid values";
}

template <> struct UiState::TypeModule<SliderHandle> {
    // ---- State: the data connection, whose value is the draft the thumb shows, and where the thumb is sliding to.
    using State = FieldInstance<SliderField>;
    static const SliderField* field(const UiState& ui, std::string_view id) {
        const auto* state = ui.instanceState<State>(id);
        return state ? &state->connection : nullptr;
    }
    // ---- Operations. Each declaration borrows its id or handle until it has run.
    // setValue is also what the user's keys and pointer run.
    static auto setValue(const Id& id, int value) {
        return Operation{"SliderHandle::setValue",
            [&id, value](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.available(id); !access) return access;
                const auto& slider = ui.fieldAt<SliderHandle>(id);
                if (value < slider.policy.range.minimum || value > slider.policy.range.maximum)
                    return usage(u"Value is outside the slider range");
                if (ui.find(id)->readOnly) return {Status::readOnly, u"Component is read only"};
                if (!slider.writable()) return usage(u"Connect an explicit write timing before editing");
                if (ui.dispatching_) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [&id, value](UiState& ui) -> Result {
                auto& slider = ui.fieldAt<SliderHandle>(id);
                const int snapped = snapSlider(slider.policy.range, value);
                if (slider.value == snapped) return {};
                // The user's own input starts its slide afterwards (startedMoving); any other change shows at once.
                ui.sliderLand(id);
                return slider.edit(ui, SliderHandle(&ui, ui.componentLifetime(id), id), snapped);
            }};
    }
    static auto focus(const Id& id) {
        return Operation{"SliderHandle::focus",
            [&id](UiState& ui, const UsageError&) -> Result {
                if (auto access = ui.available(id); !access) return access;
                return ui.focusable(*ui.find(id));
            },
            [&id](UiState& ui) { return ui.focus(id); }};
    }
    static auto confirm(const SliderHandle& handle) { return confirmOperation(handle, "SliderHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the slider has none.
    static std::optional<Result> perform(const PerformContext& c) {
        const SliderHandle slider(&c.ui, c.ui.componentLifetime(c.ref.id), c.ref.id);
        if (c.verb == Verb::setValue) {
            const auto* value = std::get_if<int>(&c.argument);
            if (!value) return c.invalidArgument();
            return c.ui.performDeclared(slider.id_, setValue(slider.id_, *value));
        }
        if (c.verb == Verb::focus) return c.ui.performDeclared(slider.id_, focus(slider.id_));
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (c.verb == Verb::confirm && c.ui.fieldAt<SliderHandle>(slider.id_).confirmed)
            return c.ui.performDeclared(slider.id_, confirm(slider));
        return std::nullopt;
    }
    static SliderHandle create(UiState& ui, Component control, SliderRange range) {
        OperationScope scope(&ui);
        const Id id = ui.addInstance(std::move(control));
        auto& slider = ui.fieldAt<SliderHandle>(id);
        slider.policy.range = range;
        slider.value = slider.sourceValue = slider.origin = range.minimum;
        return SliderHandle(&ui, ui.componentLifetime(id), id);
    }
    // ---- The user's input.
    static Result userSetValue(UiState& ui, const Id& id, int value) {
        return ui.runOperation(id, CallChannel::semantic, setValue(id, value));
    }
    // Where the thumb is shown now, as a share of the track.
    static double displayRatio(const UiState& ui, std::string_view id) {
        if (auto animated = ui.sliderAnimatedRatio(id)) return *animated;
        const auto& slider = *field(ui, id);
        // The held thumb is drawn at the pointer on the track of the latest frame, so its share is measured there.
        const auto& drag = ui.sliderDrag_;
        if (drag && drag->held && drag->id == id) return trackShare(drag->x, drag->seenOrigin, drag->seenWidth);
        return sliderShare(slider.policy.range, slider.value);
    }
    // Slides the thumb from `from`, where it is shown, to the slider's value.
    static void slide(UiState& ui, const Id& id, double from) {
        auto* state = ui.instanceState<State>(id);
        if (!state) return;
        auto& slider = state->connection;
        ui.animations_.start(id, from, sliderShare(slider.policy.range, slider.value));
        slider.heading = slider.value;
    }
    // The value changed through the user's own input on this slider: slide the thumb from where it was shown.
    static void startedMoving(UiState& ui, const Id& id, double from, int valueBefore) {
        const auto* slider = field(ui, id);
        if (!slider || slider->value == valueBefore || !ui.motionEnabled()) return;
        slide(ui, id, from);
    }
    // Pointer x the thumb is drawn at while the pointer holds it (a drag, or any press with motion off).
    static std::optional<int> heldX(const UiState& ui, std::string_view id) {
        const auto& drag = ui.sliderDrag_;
        if (drag && drag->held && ui.pointerArmed_ == id && drag->id == id) return drag->x;
        return std::nullopt;
    }
    // The drag ended while holding the thumb off its tick. Letting go slides it there from the pixel it was drawn at;
    // an interruption (capture loss, focus move, a new press) puts it on the tick at once.
    static void endDrag(UiState& ui, const SliderDrag& drag, bool release) {
        const auto* slider = field(ui, drag.id);
        if (!release || !drag.held || !slider || !ui.motionEnabled()) return;
        const double from = trackShare(drag.x, drag.seenOrigin, drag.seenWidth);
        if (std::abs(from - sliderShare(slider->policy.range, slider->value)) < 1e-9) return;
        slide(ui, drag.id, from);
    }
};

Result UiState::sliderPointerDown(const Id& id, int x, Rect track, float scale) {
    OperationScope operation(this);
    if (pointerArmed_ != id || track.w <= 0) return {Status::invalidValue, u"No slider drag is active"};
    // With motion the thumb stays on its tick (sliding there after a value change) until the pointer
    // moves like a drag; without motion it follows the pointer from the press, as in #73.
    sliderDrag_ = SliderDrag{id, static_cast<double>(track.x), static_cast<double>(track.w), x, x, !motionEnabled(),
                              static_cast<double>(track.x), static_cast<double>(track.w), static_cast<int>(std::lround(sliderDragThresholdDip * std::max(scale, 0.f)))};
    return sliderPointer(id, x);
}
Result UiState::sliderPointer(const Id& id, int x) {
    using Module = TypeModule<SliderHandle>;
    OperationScope operation(this);
    if (pointerArmed_ != id || !sliderDrag_ || sliderDrag_->id != id) return {Status::invalidValue, u"No slider drag is active"};
    sliderDrag_->x = x;
    if (!sliderDrag_->held && std::abs(x - sliderDrag_->pressX) > sliderDrag_->threshold) {
        // A real drag: the thumb follows the hand, so a running slide to a tick is dropped.
        sliderDrag_->held = true;
        sliderLand(id);
    }
    const bool held = sliderDrag_->held;
    const auto basis = *sliderDrag_;
    const auto& slider = fieldAt<SliderHandle>(id);
    const double from = Module::displayRatio(*this, id);
    const int before = slider.value;
    double ratio = trackShare(x, basis.origin, basis.width);
    double value = static_cast<double>(slider.policy.range.minimum) +
                   ratio * (static_cast<double>(slider.policy.range.maximum) - slider.policy.range.minimum);
    auto result = Module::userSetValue(*this, id, static_cast<int>(std::floor(value + 0.5)));
    if (!held) Module::startedMoving(*this, id, from, before);
    return result;
}
std::optional<int> UiState::sliderDragX(std::string_view id) const {
    if (sliderDrag_ && pointerArmed_ == id && sliderDrag_->id == id) return sliderDrag_->x;
    return std::nullopt;
}
// A thumb transition is live only while it is still heading to the slider's current value: any
// other change (application code, undo, a semantic or UIA set, the data source) leaves it stale
// and the thumb is drawn at the new value at once.
bool UiState::sliderTransitionLive(std::string_view id) const {
    if (!animations_.active(id)) return false;
    const auto* slider = TypeModule<SliderHandle>::field(*this, id);
    return slider && slider->heading == slider->value;
}
std::optional<double> UiState::sliderAnimatedRatio(std::string_view id) const {
    if (!sliderTransitionLive(id)) return std::nullopt;
    return animations_.value(id);
}
void UiState::endSliderDrag(bool slide) {
    if (!sliderDrag_) return;
    const auto drag = *sliderDrag_;
    sliderDrag_.reset();
    TypeModule<SliderHandle>::endDrag(*this, drag, slide);
}
// The latest frame's track for the dragged slider: the held thumb is drawn on it, wherever layout moved it.
void UiState::sliderTrackRefresh(const Frame& frame) {
    if (!sliderDrag_) return;
    if (const auto* item = findPlacement(frame, sliderDrag_->id); item && item->sliderTrack.w > 0) {
        sliderDrag_->seenOrigin = item->sliderTrack.x;
        sliderDrag_->seenWidth = item->sliderTrack.w;
    }
}
// The thumb is at its value from now on: nothing slides (any change that is not the user's own input on the slider).
void UiState::sliderLand(std::string_view id) { animations_.cancel(id); }

namespace {
using Module = UiState::TypeModule<SliderHandle>;
using S = ComponentState;
class Slider final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::error, S::conflict}); }
    std::optional<std::u16string> displayText(const UiState& ui, const Component& c) const override {
        if (const auto* slider = Module::field(ui, c.id)) return numberText(slider->value);
        return std::nullopt;
    }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        if (const auto* slider = Module::field(ui, c.id)) {
            s.sourceConflict = diverged(slider->connected, slider->origin, slider->sourceValue, slider->value);
            s.range = slider->policy.range;
            s.numericValue = slider->value;
        }
    }
    void describeAdmissions(const UiState& ui, const Component& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto* slider = Module::field(ui, c.id);
        if (slider && !c.readOnly && slider->writable()) out.push_back(Admission::edit);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.admits(Admission::edit)) out.push_back(Verb::setValue);
    }
    bool confirmPending(const UiState& ui, const Component& c) const override {
        const auto* slider = Module::field(ui, c.id);
        return slider && bool(slider->confirmed);
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (!c.ref.item) return Module::perform(c);
        return std::nullopt;
    }
    std::string_view name() const override { return "slider"; }
    Role role() const override { return Role::slider; }
    bool requiresTypedCreation() const override { return true; }
    bool beginValueDrag(UiState& ui, const Placement& p, int x, float scale) const override { ui.sliderPointerDown(p.id, x, p.sliderTrack, scale); return true; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<SliderHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        auto semantics = *c.ui.describe(c.control.id);
        // The ring frames the title and the track, so both keep a ring's thickness from its edge; the track also leaves room
        // for the enlarged thumb at its ends. All of it is reserved whether or not the slider is focused.
        const int ring = focusRingWidth(c.ui, c.appearance, c.scale);
        const int thumb = scaled(c.scale, AppearanceCalls(c.appearance, c.ui).componentPresentation().bodySpacing);
        int line = c.measure.lineHeight(p.textSize), trackHeight = scaled(c.scale, c.presentation().sliderHeight);
        const int pad = std::max(scaled(c.scale, c.presentation().sliderPad), ring + (thumb + 1) / 2);
        auto title = semantics.name + u": " + semantics.value + (semantics.enabled ? u"" : c.presentation().disabledSuffix);
        if (semantics.sourceConflict) title += c.presentation().conflictSuffix;
        p.lines = block(c.measure, title, p.textSize, std::max(1, c.width - 2 * ring));
        for (auto& l : p.lines) { l.bounds.x += ring; l.bounds.y += ring; }
        int y = ring + heightOf(p.lines) + scaled(c.scale, c.presentation().gapSmall);
        p.sliderTrack = {pad, y, std::max(1, c.width - 2 * pad), trackHeight};
        y += trackHeight + ring;
        y = errorLines(c, y, semantics);
        p.bounds = {0, 0, c.width, std::max(y, line)};
    }
    void paint(ComponentPaint& c) const override {
        const auto& item = c.placement; auto palette = c.palette();
        if (c.focusVisible) {  // the ring frames the title and the track; error text stays outside it
            const int ring = focusRingWidth(c.ui, c.appearance, c.scale);
            c.focusRing({item.bounds.x, item.bounds.y, item.bounds.w, item.sliderTrack.y + item.sliderTrack.h + ring - item.bounds.y},
                         scaled(c.scale, AppearanceCalls(c.appearance, c.ui).radius()), c.backdrop(), c.semantics.invalid);
        }
        paintLines(c, item.lines, item.textSize, c.semantics.enabled ? palette.text : palette.muted);
        paintErrors(c, item.errorLines, item.textSize, palette.error);
        auto track = item.sliderTrack; int thickness = scaled(c.scale, c.presentation().focus);
        c.fill({track.x, track.y + track.h / 2 - thickness / 2, track.w, thickness}, c.semantics.enabled ? palette.outline : palette.border);
        if (c.semantics.range && c.semantics.numericValue) {
            int x = track.x + static_cast<int>(std::lround(track.w * sliderShare(*c.semantics.range, *c.semantics.numericValue)));
            // While the pointer holds the thumb it sits under the pointer (kept on the current track);
            // the value is still the snapped one. Releasing or interrupting the drag slides it back to the
            // tick, and a value change from the user's own input slides it to the new tick (#75).
            if (const auto animated = c.ui.sliderAnimatedRatio(item.id)) x = track.x + static_cast<int>(std::lround(track.w * *animated));
            else if (const auto held = Module::heldX(c.ui, item.id)) x = std::clamp(*held, track.x, track.x + track.w);
            int size = scaled(c.scale, c.focusVisible ? AppearanceCalls(c.appearance, c.ui).componentPresentation().bodySpacing : AppearanceCalls(c.appearance, c.ui).componentPresentation().rowPadding);
            Rect thumb{x - size / 2, track.y + (track.h - size) / 2, size, size};
            c.rounded(thumb, size / 2, c.semantics.enabled ? palette.accent : palette.muted);
            if (c.hovered()) c.hover(thumb, size / 2);  // anywhere on the slider marks the thumb
        }
    }
    bool handlesKey(const UiState&, const Component&, KeyPress key) const override { return plainKey(key) && arrowKey(key.key); }
    Result keyDown(UiState& ui, KeyPress key) const override {
        UiState::OperationScope operation(&ui);
        const Id id = ui.focused();
        const auto& slider = *Module::field(ui, id);
        const long long lo = slider.policy.range.minimum, hi = slider.policy.range.maximum, step = slider.policy.range.step,
                        value = slider.value;
        long long target = value;
        switch (key.key) {
        case Key::home: target = lo; break;
        case Key::end: target = hi; break;
        case Key::right: case Key::up:
            if (value < hi) target = std::min(hi, lo + ((value - lo) / step + 1) * step);
            break;
        case Key::left: case Key::down:
            if (value > lo) target = lo + ((value - lo - 1) / step) * step;
            break;
        default: return {};
        }
        const double from = Module::displayRatio(ui, id);
        auto result = Module::userSetValue(ui, id, static_cast<int>(target));
        Module::startedMoving(ui, id, from, static_cast<int>(value));
        return result;
    }
    void pointerDown(UiState& ui, const Component& c, std::optional<std::size_t> option) const override { ui.armPointer(c.id, option); }
    Result pointerUp(UiState&, const PointerRelease&) const override { return {}; }
};
}
const ComponentType& sliderType() {
    static const Slider type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using SliderModule = detail::UiState::TypeModule<SliderHandle>;
Query<SliderHandle> Ui::addSlider(ComponentConfig config, SliderRange range) {
    constexpr std::string_view operation = "Ui::addSlider";
    return detail::UiState::publicBoundary(state_.get(), [&]() -> Query<SliderHandle> {
        detail::Component component(ComponentKind::slider, std::move(config));
        Result validRange = range.minimum >= range.maximum || range.step <= 0
            ? Result{Status::invalidValue, u"range needs minimum < maximum and a positive step"} : Result{};
        if (auto admitted = detail::admitCreation(*state_, component, operation, std::move(validRange)); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, SliderModule::create(*state_, std::move(component), range)};
    }, operation);
}
Result SliderHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result SliderHandle::onBlur(std::function<void()> callback) const {
    return detail::UiState::execute(*this, detail::Operation{"SliderHandle::onBlur",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [&](detail::UiState& ui) -> Result {
            if (callback) ui.blurCallbacks_.insert_or_assign(id_, std::move(callback));
            else ui.blurCallbacks_.erase(id_);
            return {};
        }});
}
Result SliderHandle::setValue(int value) const {
    return detail::UiState::execute(*this, SliderModule::setValue(id_, value));
}
Result SliderHandle::useLatest() const {
    return detail::UiState::execute(*this, detail::UiState::useLatestOperation(*this, "SliderHandle::useLatest"));
}
Result SliderHandle::focus() const {
    return detail::UiState::execute(*this, SliderModule::focus(id_));
}
Result SliderHandle::enable(bool enabled) const {
    return detail::UiState::execute(*this, detail::Operation{"SliderHandle::enable",
        [this](detail::UiState& ui, const detail::UsageError&) { return ui.configurationAccess(id_); },
        [this, enabled](detail::UiState& ui) -> Result { ui.enable(id_, enabled); return {}; }});
}
Result SliderHandle::connectSource(Source<int> source) const {
    // The initial value is read once, before the semantic capture; the validation after the capture does not read again.
    bool initialAccepted = false;
    return detail::UiState::execute(*this, detail::Operation{"SliderHandle::connectSource",
        [&](detail::UiState& ui, const detail::UsageError& usage) -> Result {
            if (auto r = ui.configurationAccess(id_); !r) return r;
            if (!source.read || !source.subscribe) return usage(u"A numeric source requires read and subscribe");
            if (initialAccepted) return {};
            auto initial = detail::UiState::SliderConnection::validateInitial(ui, *this, source, "SliderHandle::connectSource");
            initialAccepted = bool(initial);
            return initial;
        },
        [&](detail::UiState& ui) { return ui.fieldAt<SliderHandle>(id_).connect(ui, id_, std::move(source)); }});
}
Result SliderHandle::connectImmediate(std::function<Result(const Change<SliderHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<SliderHandle>(id_); }, std::move(write), true));
}
Result SliderHandle::connectConfirmed(std::function<Result(const Change<SliderHandle>&)> write) const {
    return detail::UiState::execute(*this, detail::UiState::fieldWriteOperation(id_,
        [this](detail::UiState& ui) -> auto& { return ui.fieldAt<SliderHandle>(id_); }, std::move(write), false));
}
Result SliderHandle::confirm() const {
    return detail::UiState::execute(*this, SliderModule::confirm(*this));
}
Query<ComponentSnapshot> SliderHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
Query<int> SliderHandle::draft() const {
    return detail::UiState::operate(*this, [&]() -> Query<int> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, ui_->fieldAt<SliderHandle>(id_).value};
    });
}
}
