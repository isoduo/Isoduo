// The progress bar component type module (module.hpp says what a module holds).
#include "module.hpp"
#include "../read_connection.hpp"
#include <stdexcept>

namespace isoduo {
namespace detail {
template <> struct TypeModule<ProgressHandle> {
    // ---- State: the read-only source and its subscription.
    struct State final : InstanceState {
        ReadConnection<int> connection;
        void unsubscribe() override { connection.unsubscribe(); }
    };
    // ---- Operations. A check step gets the read layer of the component context, an apply step the write layer; each
    // declaration borrows its arguments until it has run. A progress bar offers the semantic tree no action, so only the
    // typed handle runs them.
    static auto connectSource(Source<int>& source) {
        return Operation{"ProgressHandle::connectSource",
            [&source](const ComponentRead& c, const UsageError& usage) -> Result {
                if (auto access = c.configurationAccess(); !access) return access;
                if (!source.read || !source.subscribe) return usage(u"A numeric source requires read and subscribe");
                return {};
            },
            [&source](ComponentWrite& c) -> Result {
                if (auto result = ReadConnection<int>::replaceDisplay(c, std::move(source),
                        "ProgressHandle::connectSource: unsubscribe", &State::connection); !result) return result;
                c.invalidate();
                return {};
            }};
    }
};

namespace {
using Module = TypeModule<ProgressHandle>;
class Progress final : public ComponentType {
public:
    std::unique_ptr<InstanceState> createState(const Component&) const override { return std::make_unique<Module::State>(); }
    bool supportsState(ComponentState state) const override { return supports(state, {ComponentState::normal}); }
    void describe(const ComponentRead& c, ComponentSnapshot& s) const override {
        ReadConnection<int>::Reader reader;
        const auto inspected = c.inspectInstance("Progress::describe", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto* state = instance.state<Module::State>();
            if (!state) return {Status::notFound, {}};
            reader = state->connection.hold();
            return {};
        });
        if (!inspected) return;
        s.readOnly = true;
        if (const auto read = reader.read(c, "Progress::describe: read").value) {
            int displayed = std::clamp(*read, 0, 100);
            s.numericValue = displayed;
            s.value = numberText(displayed) + u"%";
        }
    }
    std::string_view name() const override { return "progress"; }
    Role role() const override { return Role::progress; }
    bool requiresTypedCreation() const override { return true; }
    bool needsName() const override { return false; }
    bool handlesKey(const ComponentRead&, KeyPress) const override { return false; }
    ComponentHandle handle(const HandleIssuer& c) const override { return c.handle<ProgressHandle>(); }
    void arrange(ComponentLayout& c) const override {
        auto& p = c.placement;
        auto semantic = *c.read().describe();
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
using ProgressModule = detail::TypeModule<ProgressHandle>;
Query<ProgressHandle> Ui::addProgress(ComponentConfig config) {
    return detail::add<ProgressHandle>(state_.get(), ComponentKind::progress, std::move(config), "Ui::addProgress");
}
Result ProgressHandle::remove() const {
    return detail::execute(*this, detail::removeOperation());
}
Result ProgressHandle::connectSource(Source<int> source) const {
    return detail::execute(*this, ProgressModule::connectSource(source));
}
Query<ComponentSnapshot> ProgressHandle::describe() const {
    return detail::describeOf(*this);
}
}
#include "component_wall.hpp"
