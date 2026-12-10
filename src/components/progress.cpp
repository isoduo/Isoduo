// The progress bar component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../field_connection.hpp"
#include <stdexcept>

namespace isoduo {
namespace detail {
template <> struct UiState::TypeModule<ProgressHandle> {
    // ---- State: the read-only source and its subscription.
    struct State final : InstanceState {
        Source<int> source;
        std::function<void()> disconnect;
        void unsubscribe() override { if (disconnect) disconnect(); }
    };
    // ---- Operations. Each declaration borrows its id and arguments until it has run. A progress bar offers the
    // semantic tree no action, so only the typed handle runs them.
    static auto connectSource(const Id& id, Source<int>& source) {
        return Operation{"ProgressHandle::connectSource",
            [&id, &source](UiState& ui, const UsageError& usage) -> Result {
                if (auto access = ui.configurationAccess(id); !access) return access;
                if (!source.read || !source.subscribe) return usage(u"A numeric source requires read and subscribe");
                return {};
            },
            [&id, &source](UiState& ui) -> Result {
                auto* state = ui.instanceState<State>(id);
                if (!state) throw std::logic_error("Component has no progress state");
                auto changed = ui.sourceNotification(ui.componentLifetime(id), id);
                if (auto r = ui.replaceSource(state->source, state->disconnect, std::move(source),
                        [&](const auto& next) { return next.subscribe(changed); }); !r) return r;
                ui.invalidate();
                return {};
            }};
    }
    static ProgressHandle create(UiState& ui, Component component) {
        CreationScope scope(ui, component);
        const Id id = ui.addInstance(std::move(component));
        return ProgressHandle(&ui, ui.componentLifetime(id), id);
    }
};

namespace {
using Module = UiState::TypeModule<ProgressHandle>;
class Progress final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {ComponentState::normal}); }
    void describe(const UiState& ui, const Component& c, ComponentSnapshot& s) const override {
        const auto* state = ui.instanceState<Module::State>(c.id);
        if (!state) return;
        s.readOnly = true;
        if (state->source.read) {
            auto read = ui.readSource(state->source.read, "Progress::describe: read");
            if (!read) return;
            int displayed = std::clamp(*read, 0, 100);
            s.numericValue = displayed;
            s.value = numberText(displayed) + u"%";
        }
    }
    std::string_view name() const override { return "progress"; }
    Role role() const override { return Role::progress; }
    bool requiresTypedCreation() const override { return true; }
    bool needsName() const override { return false; }
    bool handlesKey(const UiState&, const Component&, KeyPress) const override { return false; }
    ComponentHandle handle(UiState& ui, const Component& c) const override { return ui.typedHandle<ProgressHandle>(c); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        auto semantic = *c.ui.describe(c.component.id);
        auto title = semantic.name + (semantic.value.empty() ? u"" : u": " + semantic.value);
        p.lines = block(c.measure, title, p.textSize, c.width);
        int y = heightOf(p.lines) + scaled(c.scale, c.presentation().gapSmall);
        p.progressTrack = {0, y, std::max(0, c.width), scaled(c.scale, c.presentation().rowPadding)};
        p.progressFill = p.progressTrack;
        p.progressFill.w = static_cast<int>(static_cast<long long>(p.progressTrack.w) * semantic.numericValue.value_or(0) / 100);
        p.bounds = {0, 0, c.width, y + p.progressTrack.h};
    }
    void paint(ComponentPaint& c) const override {
        auto palette = c.palette();
        paintLines(c, c.placement.lines, c.placement.textSize, palette.text);
        // The track is the only cue of the bar's extent when no value text is shown; with text it stays decorative.
        c.fill(c.placement.progressTrack, c.semantics.value.empty() ? palette.outline : palette.border);
        if (c.placement.progressFill.w > 0) c.fill(c.placement.progressFill, palette.accent);
    }
    bool canFocus() const override { return false; }
    bool acceptsPointer() const override { return false; }
};
}
const ComponentType& progressType() {
    static const Progress type;
    return type;
}
}

// ---- The public interface: creation and the typed handle.
using ProgressModule = detail::UiState::TypeModule<ProgressHandle>;
Query<ProgressHandle> Ui::addProgress(ComponentConfig config) {
    constexpr std::string_view operation = "Ui::addProgress";
    return detail::publicBoundary(state_.get(), [&]() -> Query<ProgressHandle> {
        detail::Component component(ComponentKind::progress, std::move(config));
        if (auto admitted = detail::admitCreation(*state_, component, operation); !admitted)
            return {admitted.status, std::move(admitted.message), std::nullopt};
        return {Status::ok, {}, ProgressModule::create(*state_, std::move(component))};
    }, operation);
}
Result ProgressHandle::remove() const {
    return detail::UiState::execute(*this, detail::UiState::removeOperation(id_));
}
Result ProgressHandle::connectSource(Source<int> source) const {
    return detail::UiState::execute(*this, ProgressModule::connectSource(id_, source));
}
Query<ComponentSnapshot> ProgressHandle::describe() const {
    return detail::UiState::operate(*this, [&]() -> Query<ComponentSnapshot> { return ui_->handleDescribe(id_); });
}
}
