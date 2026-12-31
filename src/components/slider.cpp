// The slider component type module (module.hpp says what a module holds). The pointer drag and the thumb's slide (#75)
// belong to the shared UI foundation (value_drag.cpp): it keeps the capture and tells the slider of each move and of the end.
#include "module.hpp"
#include "slider_state.hpp"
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
// The thumb's place on a track as a share of it: the pointer x clamped to the track's ends.
double trackShare(double x, double origin, double width) { return std::clamp((x - origin) / width, 0.0, 1.0); }
}
std::u16string_view FieldPolicy<SliderHandle>::refusal(int value) const {
    return snapSlider(range, value) == value ? std::u16string_view() : u"Source value is outside the slider's valid values";
}

template <> struct TypeModule<SliderHandle> {
    // ---- State: the data connection, whose value is the draft the thumb shows, and where the thumb is sliding to.
    // heading: the value the thumb's running slide goes to (#75).
    struct State final : FieldInstance<SliderConnection> {
        std::optional<int> heading;
    };
    struct Draft {
        SliderRange range;
        int value;
        bool conflict;
        bool writable;
        bool confirmed;
        std::shared_ptr<const void> installation;
    };
    static std::optional<Draft> draft(const ComponentRead& c) {
        std::optional<Draft> result;
        const bool groupWrite = c.hasGroupWriteTiming();
        c.inspectInstance("Slider: inspect draft", [&](const ComponentRead::Instance& instance, bool) -> Result {
            if (const auto* state = instance.state<State>()) {
                const auto& field = state->connection;
                result = Draft{field.policy.range, field.value,
                               diverged(field.connected, field.origin, field.sourceValue, field.value),
                               field.writable(groupWrite), bool(field.confirmed), field.source.installation()};
            }
            return {};
        });
        return result;
    }
    static Draft installedDraft(const ComponentRead& c) {
        if (auto result = draft(c)) return std::move(*result);
        throw std::logic_error("Component has no field state");
    }
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer.
    // setValue is also what the user's keys and pointer run.
    static auto setValue(int value) {
        return Operation{"SliderHandle::setValue",
            [value](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.available(); !access) return access;
                const auto slider = installedDraft(c);
                if (value < slider.range.minimum || value > slider.range.maximum)
                    return usage(u"Value is outside the slider range");
                if (c.readOnly()) return {Status::readOnly, u"Component is read only"};
                if (!slider.writable) return usage(u"Connect an explicit write timing before editing");
                if (c.dispatching()) return {Status::busy, u"Operation is already executing"};
                return {};
            },
            [value](ComponentWrite& c) -> Result {
                int snapped = 0;
                bool same = false;
                if (auto access = c.inspectInstance("SliderHandle::setValue", [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& slider = instance.require<State>().connection;
                        snapped = snapSlider(slider.policy.range, value);
                        same = slider.value == snapped;
                        return {};
                    }); !access) return access;
                if (same) return {};
                // The user's own input starts its slide afterwards (startedMoving); any other change shows at once.
                c.cancelAnimation();
                return SliderConnection::edit(c, snapped);
            }};
    }
    static auto focus() {
        return Operation{"SliderHandle::focus",
            [](const ComponentRead& c, const UsageError&) -> Result {
                if (auto access = c.available(); !access) return access;
                return c.focusable();
            },
            [](ComponentWrite& c) { return c.focus(); }};
    }
    static auto enable(bool enabled) {
        return Operation{"SliderHandle::enable",
            [](const ComponentRead& c, const UsageError&) { return c.configurationAccess(); },
            [enabled](ComponentWrite& c) -> Result { c.enable(enabled); return {}; }};
    }
    static auto confirm() { return confirmOperation<SliderHandle>("SliderHandle::confirm"); }
    // A semantic verb, run from the declaration the typed handle uses; nullopt: the slider has none.
    static std::optional<Result> perform(const PerformContext& context) {
        auto c = context.write();
        if (context.verb == Verb::setValue) {
            const auto* value = std::get_if<int>(&context.argument);
            if (!value) return context.invalidArgument();
            return c.perform(setValue(*value));
        }
        if (context.verb == Verb::focus) return c.perform(focus());
        // Only with a confirmed write does the node have a confirm verb (ComponentType::confirmPending).
        if (context.verb == Verb::confirm && installedDraft(c).confirmed) {
            return c.perform(confirm());
        }
        return std::nullopt;
    }
    // ---- The user's input.
    static Result userSetValue(ComponentWrite& c, int value) { return c.runAsInput(setValue(value)); }
    // Where the thumb is shown now, as a share of the track.
    static double displayRatio(const ComponentRead& c) {
        if (auto animated = c.animatedRatio()) return *animated;
        const auto slider = installedDraft(c);
        // The held thumb is drawn at the pointer on the track of the latest frame, so its share is measured there.
        if (const auto drag = c.valueDrag(); drag && drag->held) return trackShare(drag->x, drag->seenOrigin, drag->seenWidth);
        return sliderShare(slider.range, slider.value);
    }
    // Slides the thumb from `from`, where it is shown, to the slider's value.
    static void slide(ComponentWrite& c, double from) {
        double to = 0;
        if (c.updateInstance("slider animation", [&](ComponentWrite::Instance& instance) -> Result {
                auto& state = instance.require<State>();
                const auto& slider = state.connection;
                to = sliderShare(slider.policy.range, slider.value);
                state.heading = slider.value;
                return {};
            })) c.animate(from, to);
    }
    // The value changed through the user's own input on this slider: slide the thumb from where it was shown.
    static void startedMoving(ComponentWrite& c, double from, int valueBefore) {
        if (!c.available() || c.readOnly()) return;
        const auto slider = draft(c);
        if (!slider || slider->value == valueBefore || !c.motionEnabled()) return;
        slide(c, from);
    }
    // Pointer x the thumb is drawn at while the pointer holds it (a drag, or any press with motion off).
    static std::optional<int> heldX(const ComponentRead& c) {
        const auto drag = c.valueDrag();
        if (drag && drag->held && c.armed()) return drag->x;
        return std::nullopt;
    }
    // The drag ended while holding the thumb off its tick. Letting go slides it there from the pixel it was drawn at;
    // an interruption (capture loss, focus move, a new press) puts it on the tick at once.
    static void endDrag(ComponentWrite& c, const ValueDrag& drag, bool release) {
        if (!release || !drag.held || !c.available() || c.readOnly()) return;
        const auto slider = draft(c);
        if (!slider || !c.motionEnabled()) return;
        const double from = trackShare(drag.x, drag.seenOrigin, drag.seenWidth);
        if (std::abs(from - sliderShare(slider->range, slider->value)) < 1e-9) return;
        slide(c, from);
    }
    // The pointer of the drag moved: the value under it is the user's input.
    static Result dragMoved(ComponentWrite& c) {
        const auto basis = c.valueDrag();
        if (!basis) return {Status::invalidValue, u"No slider drag is active"};
        SliderRange range;
        int before = 0;
        std::shared_ptr<const void> installation;
        if (auto access = c.inspectInstance("slider drag", [&](const ComponentRead::Instance& instance, bool) -> Result {
                const auto& slider = instance.require<State>().connection;
                range = slider.policy.range;
                before = slider.value;
                installation = slider.source.installation();
                return {};
            }); !access) return access;
        const double from = displayRatio(c);
        const double ratio = trackShare(basis->x, basis->origin, basis->width);
        const double value = static_cast<double>(range.minimum) +
                             ratio * (static_cast<double>(range.maximum) - range.minimum);
        auto result = userSetValue(c, static_cast<int>(std::floor(value + 0.5)));
        if (!basis->held && c.available()) {
            const auto current = c.valueDrag();
            const auto slider = draft(c);
            if (current && current->sequence == basis->sequence && current->x == basis->x && !current->held &&
                slider && slider->installation == installation)
                startedMoving(c, from, before);
        }
        return result;
    }
};

namespace {
using Module = TypeModule<SliderHandle>;
using S = ComponentState;
class Slider final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {S::normal, S::disabled, S::error, S::conflict}); }
    std::optional<std::u16string> displayText(const ComponentRead& c) const override {
        if (const auto slider = Module::draft(c)) return numberText(slider->value);
        return std::nullopt;
    }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        if (const auto slider = Module::draft(c)) {
            s.sourceConflict = slider->conflict;
            s.range = slider->range;
            s.numericValue = slider->value;
        }
    }
    void describeAdmissions(const ComponentRead& c, const ComponentSnapshot&, std::vector<Admission>& out) const override {
        const auto slider = Module::draft(c);
        if (slider && !c.readOnly() && slider->writable) out.push_back(Admission::edit);
    }
    void verbs(const VerbContext& c, std::vector<Verb>& out) const override {
        ComponentType::verbs(c, out);
        if (!c.item && c.admits(Admission::edit)) out.push_back(Verb::setValue);
    }
    bool confirmPending(const ComponentRead& c) const override {
        const auto slider = Module::draft(c);
        return slider && slider->confirmed;
    }
    std::optional<Result> perform(const PerformContext& c) const override {
        if (!c.ref.item) return Module::perform(c);
        return std::nullopt;
    }
    std::string_view name() const override { return "slider"; }
    Role role() const override { return Role::slider; }
    bool requiresTypedCreation() const override { return true; }
    bool beginValueDrag(ComponentWrite& c, const Placement& p, int x, float scale) const override {
        (void)c.startValueDrag(x, p.sliderTrack, scale);
        return true;
    }
    Result valueDragMoved(ComponentWrite& c) const override { return Module::dragMoved(c); }
    void valueDragEnded(ComponentWrite& c, const ValueDrag& drag, bool release) const override { Module::endDrag(c, drag, release); }
    // A slide is live only while it still heads to the slider's value.
    bool transitionLive(const InstanceState* state) const override {
        const auto* slider = dynamic_cast<const Module::State*>(state);
        return slider && slider->heading == slider->connection.value;
    }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<SliderHandle>(); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        const auto read = c.read();
        auto semantics = c.describe();
        // The ring frames the title and the track, so both keep a ring's thickness from its edge; the track also leaves room
        // for the enlarged thumb at its ends. All of it is reserved whether or not the slider is focused.
        const int ring = read.focusRingWidth(c.appearance, c.scale);
        const int thumb = scaled(c.scale, read.appearanceCalls(c.appearance).componentPresentation().bodySpacing);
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
            const int ring = c.read().focusRingWidth(c.appearance, c.scale);
            c.focusRing({item.bounds.x, item.bounds.y, item.bounds.w, item.sliderTrack.y + item.sliderTrack.h + ring - item.bounds.y},
                         scaled(c.scale, c.read().appearanceCalls(c.appearance).radius()), c.backdrop(), c.semantics.invalid);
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
            const auto read = c.read();
            if (const auto animated = read.animatedRatio()) x = track.x + static_cast<int>(std::lround(track.w * *animated));
            else if (const auto held = Module::heldX(read)) x = std::clamp(*held, track.x, track.x + track.w);
            int size = scaled(c.scale, c.focusVisible ? read.appearanceCalls(c.appearance).componentPresentation().bodySpacing : read.appearanceCalls(c.appearance).componentPresentation().rowPadding);
            Rect thumb{x - size / 2, track.y + (track.h - size) / 2, size, size};
            c.rounded(thumb, size / 2, c.semantics.enabled ? palette.accent : palette.muted);
            if (c.hovered()) c.hover(thumb, size / 2);  // anywhere on the slider marks the thumb
        }
    }
    bool handlesKey(const ComponentRead&, KeyPress key) const override { return plainKey(key) && arrowKey(key.key); }
    Result keyDown(ComponentWrite& c, KeyPress key) const override {
        return c.scoped([&]() -> Result {
            SliderRange range;
            int before = 0;
            std::shared_ptr<const void> installation;
            if (auto access = c.inspectInstance("slider keyboard edit", [&](const ComponentRead::Instance& instance, bool) -> Result {
                    const auto& slider = instance.require<Module::State>().connection;
                    range = slider.policy.range;
                    before = slider.value;
                    installation = slider.source.installation();
                    return {};
                }); !access) return access;
            const long long lo = range.minimum, hi = range.maximum, step = range.step, value = before;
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
            const double from = Module::displayRatio(c);
            auto result = Module::userSetValue(c, static_cast<int>(target));
            if (const auto slider = Module::draft(c); slider && slider->installation == installation)
                Module::startedMoving(c, from, before);
            return result;
        });
    }
    void pointerDown(ComponentWrite& c, std::optional<std::size_t> option) const override { c.armPointer(option); }
    Result pointerUp(ComponentWrite&, const PointerRelease&) const override { return {}; }
};
}
const ComponentType& sliderType() {
    static const Slider type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using SliderModule = detail::TypeModule<SliderHandle>;
Query<SliderHandle> Ui::addSlider(ComponentConfig config, SliderRange range) {
    return detail::add<SliderHandle>(state_.get(), ComponentKind::slider, std::move(config), "Ui::addSlider",
        [range](detail::ComponentWrite& c) {
            const auto installed = c.updateInstance("Ui::addSlider", [range](detail::ComponentWrite::Instance& instance) -> Result {
                auto& slider = instance.require<SliderModule::State>().connection;
                slider.policy.range = range;
                slider.value = slider.sourceValue = slider.origin = range.minimum;
                return {};
            });
            if (!installed) throw std::logic_error("New slider has no instance");
        },
        [range](const detail::ComponentRead&) {
            return range.minimum >= range.maximum || range.step <= 0
                ? Result{Status::invalidValue, u"range needs minimum < maximum and a positive step"} : Result{};
        });
}
Result SliderHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result SliderHandle::onBlur(std::function<void()> callback) const {
    return detail::execute(*this, detail::Operation{"SliderHandle::onBlur",
        [](const detail::ComponentRead& c, const detail::UsageError&) { return c.configurationAccess(); },
        [&](detail::ComponentWrite& c) -> Result {
            c.onBlur(std::move(callback));
            return {};
        }});
}
Result SliderHandle::setValue(int value) const {
    return detail::execute(*this, SliderModule::setValue(value));
}
Result SliderHandle::useLatest() const {
    return detail::execute(*this, detail::useLatestOperation<SliderHandle>("SliderHandle::useLatest"));
}
Result SliderHandle::focus() const {
    return detail::execute(*this, SliderModule::focus());
}
Result SliderHandle::enable(bool enabled) const {
    return detail::execute(*this, SliderModule::enable(enabled));
}
Result SliderHandle::connectSource(Source<int> source) const {
    // The engine reads and validates the initial value before the semantic capture, then runs the shared declaration.
    return detail::connectSliderSource(*this, std::move(source));
}
Result SliderHandle::connectImmediate(std::function<Result(const Change<SliderHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<SliderHandle>(std::move(write), true));
}
Result SliderHandle::connectConfirmed(std::function<Result(const Change<SliderHandle>&)> write) const {
    return detail::execute(*this, detail::fieldWriteOperation<SliderHandle>(std::move(write), false));
}
Result SliderHandle::confirm() const {
    return detail::execute(*this, SliderModule::confirm());
}
Query<ComponentSnapshot> SliderHandle::describe() const {
    return detail::describeOf(*this);
}
Query<int> SliderHandle::draft() const {
    return detail::inquire(*this, [&](const detail::ComponentRead& c) -> Query<int> {
        auto s = describe(); if (!s) return {s.status, s.message, std::nullopt};
        return {Status::ok, {}, SliderModule::installedDraft(c).value};
    });
}
}
#include "component_wall.hpp"
