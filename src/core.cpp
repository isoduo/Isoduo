#include "core_internal.hpp"
#include "field_connection.hpp"
#include "components/checkbox_state.hpp"
#include "components/dropdown_state.hpp"
#include "components/radio_group_state.hpp"
#include "components/slider_state.hpp"
#include "components/pages.hpp"
#include "components/text_field_state.hpp"
#include "menu_ids.hpp"
#include "palette.hpp"
#include "component_type.hpp"
#include "utf.hpp"
#include "rich_text.hpp"
#include "isoduo/diagnostics.hpp"
#include <source_location>
#include <stdexcept>
#include <tuple>
#include <cmath>
#include <limits>
#include <cstdio>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace isoduo {
namespace {
void outputDiagnostic(const std::string& message) {
#ifdef _WIN32
    auto utf16 = detail::utf16FromUtf8(message);
    std::wstring wide(utf16.begin(), utf16.end()); OutputDebugStringW(wide.c_str());
#else
    std::fputs(message.c_str(), stderr);
#endif
}
}
void detail::outputStandaloneUsage(const char* message) noexcept {
#ifdef _WIN32
    OutputDebugStringA(message);
#else
    std::fputs(message, stderr);
#endif
}
namespace {
bool validText(std::u16string_view text, std::size_t maxLength, bool allowLineFeed) {
    if (text.size() > maxLength) return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto ch = text[i];
        if ((ch < 0x20 && !(allowLineFeed && ch == u'\n')) || ch == 0x7f) return false;
        if (ch >= 0xd800 && ch <= 0xdbff) {
            if (++i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) return false;
        } else if (ch >= 0xdc00 && ch <= 0xdfff) return false;
    }
    return true;
}
// The value rule for one field: its kind decides whether a line feed is content.
bool validValue(const ComponentConfig& component, std::u16string_view text) { return validText(text, component.maxLength, component.multiline); }
bool validVisibleLines(const ComponentConfig& component) { return !component.multiline || (component.visibleLines >= 1 && component.visibleLines <= detail::maxVisibleLines); }
// What a type says about itself; a ComponentKind no type is registered for says nothing.
bool supportsTextFlow(ComponentKind kind) { const auto* type = detail::findComponentType(kind); return type && type->supportsTextFlow(); }
bool validTextAlign(TextAlign align) {
    return align == TextAlign::left || align == TextAlign::center || align == TextAlign::right || align == TextAlign::justify || align == TextAlign::distribute;
}
bool validJustifyMethod(JustifyMethod method) { return method == JustifyMethod::automatic || method == JustifyMethod::spaces || method == JustifyMethod::perCharacter; }
// Distributed alignment (the last line stretched too) is for labels: a field being typed in would respread its only line at every key.
bool admitsTextAlign(ComponentKind kind, TextAlign align) {
    const auto* type = detail::findComponentType(kind);
    return align != TextAlign::distribute || (type && type->admitsDistribute());
}
bool validTextFlow(const detail::Component& component) {
    if (!validTextAlign(component.textAlign) || !validJustifyMethod(component.justifyMethod) || !validLineSpacing(component.lineSpacing) || !validParagraphSpacing(component.paragraphSpacing)) return false;
    if (!admitsTextAlign(component.kind, component.textAlign)) return false;
    return supportsTextFlow(component.kind) || (component.textAlign == TextAlign::left && component.justifyMethod == JustifyMethod::automatic && component.lineSpacing == 1.0 && component.paragraphSpacing == 0);
}
// A rich field is a multi-line text field; the rich flag exists for no other component.
bool validRichText(const detail::Component& component) {
    const auto* type = detail::findComponentType(component.kind);
    return !component.rich || (type && type->supportsRichText() && component.multiline);
}
}
bool detail::validOptionIds(const std::vector<OptionItem>& items) {
    std::set<std::string_view> ids;
    return std::all_of(items.begin(), items.end(), [&](const auto& item) {
        return !item.value.id.empty() && ids.insert(item.value.id).second;
    });
}
using detail::validOptionIds;
bool detail::validTextValue(const ComponentConfig& component, std::u16string_view text) { return validValue(component, text); }
bool detail::validTextField(const Component& component) {
    return validValue(component, component.value) && validVisibleLines(component) && validRichText(component);
}
bool validSingleLine(std::u16string_view text, std::size_t maxLength) { return validText(text, maxLength, false); }
bool validMultiLine(std::u16string_view text, std::size_t maxLength) { return validText(text, maxLength, true); }
void EditSession::select(unsigned anchor, unsigned caret) {
    if (composing) cancelComposition();
    auto clamp = [&](unsigned pos) {
        pos = std::min(pos, static_cast<unsigned>(text.size()));
        if (pos && pos < text.size() && text[pos] >= 0xdc00 && text[pos] <= 0xdfff &&
            text[pos - 1] >= 0xd800 && text[pos - 1] <= 0xdbff) --pos;
        return pos;
    };
    selection = {clamp(anchor), clamp(caret)};
    caretUpstream = false;
    ++selectionChanges;
}
void EditSession::startComposition() {
    if (composing) return;
    composing = true; preedit.clear(); preeditCaret = 0;
}
void EditSession::cancelComposition() { composing = false; preedit.clear(); preeditCaret = 0; }
void detail::setComposition(EditSession& session, std::u16string value, unsigned caret) noexcept {
    session.startComposition();
    session.preedit = std::move(value);
    session.preeditCaret = std::min(caret, static_cast<unsigned>(session.preedit.size()));
}
std::u16string detail::compositionText(const EditSession& session) {
    auto value = session.text;
    if (session.composing) value.replace(session.begin(), session.end() - session.begin(), session.preedit);
    return value;
}
Result EditSession::updateComposition(std::u16string_view value, unsigned caret) noexcept {
    return detail::publicOperation(nullptr, [&] {
        detail::setComposition(*this, std::u16string(value), caret);
        return Result{};
    });
}
Query<std::u16string> EditSession::visible() const noexcept {
    return detail::publicOperation(nullptr, [&]() -> Query<std::u16string> {
        if (composing && end() > text.size()) {
            detail::outputStandaloneUsage("Isoduo usageError EditSession::visible: Selection is outside the text\n");
            return {Status::invalidValue, {}, {}};
        }
        return {Status::ok, {}, detail::compositionText(*this)};
    });
}
detail::UiState::OperationScope::OperationScope(UiState* state, bool deferCapture)
    : state_(state && std::this_thread::get_id() == state->owner_ ? state : nullptr),
      scope_(state_ ? &state_->operations_ : nullptr) {
    if (state_ && !deferCapture) enter();
}
bool detail::UiState::OperationScope::willCapture() const {
    return scope_.canCapture() && !state_->stopped() && !state_->semanticSubscribers_.empty() &&
        !state_->semanticInspecting_;
}
bool detail::UiState::OperationScope::enter() {
    return scope_.enter(willCapture(), [&] {
        struct Reset { bool& inspecting; ~Reset() { inspecting = false; } } reset{state_->semanticInspecting_};
        state_->semanticInspecting_ = true;
        state_->semanticBefore_ = state_->semanticSnapshot();
    });
}
std::optional<Result> detail::UiState::OperationScope::enterForComponent(std::string_view id) {
    if (!state_ || scope_.active()) return std::nullopt;
    std::weak_ptr<void> lifetime;
    if (willCapture())
        if (const auto* component = state_->components_.find(id)) lifetime = component->lifetime;
    if (!enter()) return std::nullopt;
    return state_->componentAdmission(id, &lifetime);
}
Result detail::UiState::OperationScope::beginForComponent(std::string_view id) {
    return enterForComponent(id).value_or(Result{});
}
detail::UiState::OperationScope::~OperationScope() noexcept(false) {
    // Do not publish changes or invoke more callbacks while a failed operation unwinds.
    if (scope_.leave() && !state_->stopped()) {
        state_->commitRemovals();
        if (!state_->stopped() && !state_->semanticSubscribers_.empty() && !state_->semanticInspecting_) {
            struct Reset { bool& inspecting; ~Reset() { inspecting = false; } } reset{state_->semanticInspecting_};
            state_->semanticInspecting_ = true;
            state_->semanticDiff();
        }
    }
}
std::array<std::size_t, 9> detail::UiState::storageCounts() const {
    std::size_t members = 0;
    components_.readById([&](const Id&, const ComponentStore::Record& record) {
        members += PageModule::memberCount(ComponentRead::Instance(record.state.get()));
    });
    return {components_.size(), pageMembers_.size(), members, actions_.size(), errors_.size(),
            tooltips_.size(), components_.size(),
            confirmationGroups_.size(), operations_.queuedRemovals()};
}
void detail::UiState::stop(std::string_view where, std::exception_ptr exception) noexcept {
    stop(StopReasonKind::applicationException, where, exception);
}


void detail::UiState::stop(StopReasonKind kind, std::string_view where, std::exception_ptr exception) noexcept try {
    if (stopped()) return;
    stopAdmission_->store(true, std::memory_order_release);
    auto reason = std::make_shared<StopReason>(StopReason{kind, std::string(where), {}});
    stopReason_ = reason;
    semanticPending_.clear();
    closedMenuOwners_.clear();
    discardFrameRequests();
    if (exception) {
        try {
            std::rethrow_exception(exception);
        } catch (const std::exception& error) {
            reason->message = error.what();
        } catch (...) {
            // The stop reason records the kind and call site for a non-standard exception.
            reason->message.clear();
        }
    }
    std::string diagnostic = std::string("Isoduo uiStopped [") + stopReasonCode(reason->kind) + "] " + reason->where;
    if (!reason->message.empty()) diagnostic += ": " + reason->message;
    diagnosticMessages.push_back(diagnostic);
    outputDiagnostic(diagnostic + "\n");
} catch (...) {
    // Recording the reason and emitting the diagnostic are part of stopping.
    std::terminate();
}

bool detail::ownedByCallingThread(const UiState* state) noexcept {
    return state && std::this_thread::get_id() == state->owner_;
}
bool detail::stoppedByOwner(const UiState* state) noexcept { return state->stopped(); }
void detail::stopAfterInternalError(UiState* state, std::string_view where, std::exception_ptr exception) noexcept {
    state->stop(StopReasonKind::internalError, where, exception);
}

Result detail::UsageError::operator()(std::u16string message) const {
    if (channel == CallChannel::typed) return ui_.rejectUsage(operation, std::move(message), component);
    return {Status::invalidValue, std::move(message)};
}

std::function<void()> detail::UiState::sourceNotification(
    std::weak_ptr<void> lifetime, Id id, std::function<bool()> current, void (*changed)(ComponentWrite&)) {
    // The id is shared, so that a run keeps it without allocating.
    return [this, owner = owner_, lifetime = std::move(lifetime), id = std::make_shared<const Id>(std::move(id)),
            changed, current = std::make_shared<const std::function<bool()>>(std::move(current))] {
        if (std::this_thread::get_id() != owner || lifetime.expired() || stopped()) return;
        if (!(*current)()) return;
        // Application code run from here on may overwrite or clear this function, which destroys what it captured:
        // only these copies are read below.
        UiState& ui = *this;
        const auto kept = id;
        const auto handler = changed;
        const auto stillCurrent = current;
        const auto alive = lifetime;
        detail::publicOperation(&ui, [&] {
            if (ui.operations_.admission(*kept, ui.stopped(), alive) != Status::ok) return;
            if (handler) {
                OperationScope operation(&ui);
                // Semantic capture can replace the source or remove the component.
                if (ui.operations_.admission(*kept, ui.stopped(), alive) != Status::ok ||
                    !(*stillCurrent)()) return;
                auto* component = ui.find(*kept);
                if (!component) throw std::logic_error("Component has no record");
                ComponentWrite write(ui, *component);
                handler(write);
            }
            else if (ui.invalidate_) ui.invalidate_();
        });
    };
}
Result detail::UiState::componentAdmission(std::string_view id, const std::weak_ptr<void>* lifetime) const {
    const auto admission = lifetime ? operations_.admission(id, stopped(), *lifetime) :
                                      operations_.lookupAdmission(id, stopped());
    if (admission == Status::failed) return {admission, u"UI is stopped"};
    if (admission == Status::notFound) return {admission, std::u16string(componentGone)};
    return {};
}

void detail::UiState::commitRemovals() {
    operations_.commitRemovals([&] { return stopped(); }, [&](const Id& id) { return retireComponent(id); },
                               [&] { if (invalidate_) invalidate_(); });
}

bool detail::UiState::retireComponent(const Id& id) {
    // Removal never asks the native IME to complete preedit or validates the discarded draft.
    if (composing_ == id) compositionCancel();
    blurCallbacks_.erase(id);
    if (focus_ == id) {
        moveFocus({});
        if (stopped()) return false;
    }
    if (menu_ && menu_->target == id) closeMenu();
    menuAttachments_.erase(id);
    if (keyArmed_ == id) keyArmed_.clear();
    if (pointerArmed_ == id) { pointerArmed_.clear(); pointerOption_.reset(); pointerOptionValue_.reset(); sliderDrag_.reset(); }
    animations_.cancel(id);  // a component's display transitions end with it
    if (tooltipHover_ == id) tooltipHover_.clear();
    for (auto& [key, dialog] : dialogs_) if (dialog.opener == id) dialog.opener.clear();
    if (auto member = pageMembers_.find(id); member != pageMembers_.end()) {
        const auto borrow = borrowComponent("remove: page member");
        auto* owner = components_.find(member->second.first);
        if (!owner) throw std::logic_error("Component has no pages");
        PageModule::removeMember(ComponentWrite::Instance(owner->state.get()), member->second.second, id);
        pageMembers_.erase(member);
    }
    confirmationGroups_.removeButton(id);
    if (const auto button = confirmationGroups_.removeField(id))
        actions_.erase(*button);
    if (auto tip = tooltipIds.find(id); tip != tooltipIds.end()) {
        overlayIds.erase(tip->second);
        semanticInstances_.erase(tip->second);
        tooltipIds.erase(tip);
    }
    actions_.erase(id); errors_.erase(id); tooltips_.erase(id); diagnosedNames_.erase(id);
    textScrolls_.erase(id);  // may point into the instance state released below
    releaseInstanceState(id);
    visibility_.erase(id);
    semanticBounds_.erase(id); semanticOptions_.erase(id); semanticPositions_.erase(id);
    std::erase(semanticOrder_, id);
    components_.retire(id);
    semanticInstances_.erase(id);
    return true;
}
Id detail::UiState::addInstance(Component component) {
    Id id = component.id;
    auto state = componentType(component.kind).createState(component);
    components_.insert(std::move(component), std::move(state));
    return id;
}
// The generic end of a type's state at the removal safe point: subscriptions first, then the state itself.
void detail::UiState::releaseInstanceState(const Id& id) {
    const auto entry = components_.find(id);
    if (!entry) return;
    // Detached first: nothing the unsubscribe reaches can find a state that is going away.
    if (auto state = std::move(entry->state))
        callApplication(Stop{"releaseInstanceState: unsubscribe"}, std::array<bool*, 0>{}, [&] { state->unsubscribe(); });
}
void detail::UiState::recordDiagnostic(const std::string& message) {
    diagnosticMessages.push_back(message);
    outputDiagnostic(message);
}
void detail::UiState::focusCuesChanged() {
    refreshTooltips();
    if (invalidate_) invalidate_();
}
void detail::UiState::pointerPressed() {
    if (!keyboardCues_) return;
    keyboardCues_ = false;
    focusCuesChanged();
}
void detail::UiState::setSystemKeyboardCues(bool enabled) {
    if (systemCues_ == enabled) return;
    systemCues_ = enabled;
    focusCuesChanged();
}
Result detail::UiState::setPresentation(const PresentationSettings& settings) {
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (settings.textSize < minTextSize || settings.textSize > maxTextSize ||
        (settings.density != Density::standard && settings.density != Density::compact) ||
        (settings.hover != Hover::on && settings.hover != Hover::off) ||
        (settings.focusIndicator != FocusIndicatorMode::automatic && settings.focusIndicator != FocusIndicatorMode::always &&
         settings.focusIndicator != FocusIndicatorMode::never) ||
        (settings.focusRingWidth && (*settings.focusRingWidth < minFocusRingWidth || *settings.focusRingWidth > maxFocusRingWidth)) ||
        (settings.focusRingRadius && (*settings.focusRingRadius < minFocusRingRadius || *settings.focusRingRadius > maxFocusRingRadius)) ||
        (settings.motion != Motion::automatic && settings.motion != Motion::off))
        return rejectUsage("Ui::setPresentation", u"settings contains an invalid text size, density, hover, focus or motion value");
    if (settings.variant.name == "high-contrast") return {Status::notSupported, u"High contrast is a later phase"};
    if (settings.variant.name != "light" && settings.variant.name != "dark") return {Status::notFound, u"Unknown theme variant"};
    if (settings == presentation_) return {};
    auto reflows = presentation_;  // the focus and motion modes alone change no layout or font
    reflows.focusIndicator = settings.focusIndicator;
    reflows.motion = settings.motion;
    const bool reflow = !(reflows == settings);
    if (settings.variant != presentation_.variant || settings.density != presentation_.density ||
        settings.textSize != presentation_.textSize || settings.fontFamily != presentation_.fontFamily)
        invalidateDrawings();
    const auto previousMotion = motionPreference();
    presentation_ = settings;
    if (reflow) ++layoutRevision_;
    refreshTooltips();
    if (auto r = effectiveMotionChanged(previousMotion); !r) return r;
    if (reflow && presentationChanged_) presentationChanged_();
    if (invalidate_) invalidate_();
    return {};
}
namespace {
Palette applyOverrides(Palette palette, const std::vector<PaletteOverride>& overrides, std::string_view appearance, const ThemeVariant& variant) {
    for (const auto& entry : overrides)
        if (entry.appearance == appearance && entry.variant == variant) setPaletteValue(palette, entry.role, entry.value);
    return palette;
}
std::u16string ascii16(const std::string& text) { return std::u16string(text.begin(), text.end()); }
}
Palette detail::UiState::effectivePalette(const Appearance& appearance, const ThemeVariant& variant) {
    const AppearanceCalls calls(appearance, *this);
    auto palette = calls.palette(variant);
    if (isBuiltinAppearance(appearance) && !paletteOverrides_.empty())
        palette = applyOverrides(palette, paletteOverrides_, calls.name(), variant);
    palette.focus = palette.focusColor();  // settled here for every appearance: the ring is the accent unless the palette or an override pinned it
    return palette;
}
Query<Palette> detail::UiState::queryPalette(const Appearance& appearance, const ThemeVariant& variant) {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, {}, {}};
    if (!AppearanceCalls(appearance, *this).supports(variant)) return {Status::invalidValue, u"Appearance does not support this theme variant", {}};
    return {Status::ok, {}, effectivePalette(appearance, variant)};
}
Result detail::UiState::setPaletteOverrides(std::vector<PaletteOverride> overrides) {
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    std::u16string problems;
    auto reject = [&](const std::string& text) { problems += (problems.empty() ? u"" : u"; ") + ascii16(text); };
    std::vector<std::pair<const Appearance*, ThemeVariant>> affected;
    for (std::size_t i = 0; i < overrides.size(); ++i) {
        const auto& entry = overrides[i];
        const auto* appearance = builtinAppearance(entry.appearance);
        if (!appearance) { reject("unknown appearance \"" + entry.appearance + "\""); continue; }
        const AppearanceCalls calls(*appearance, *this);
        if (!calls.supports(entry.variant)) { reject(entry.appearance + " does not support theme variant \"" + entry.variant.name + "\""); continue; }
        Palette scratch = calls.palette(entry.variant);
        if (!setPaletteValue(scratch, entry.role, entry.value)) { reject("invalid palette value for role \"" + entry.role + "\" of " + entry.appearance + " / " + entry.variant.name); continue; }
        bool repeated = false;
        for (std::size_t j = 0; j < i; ++j)
            repeated = repeated || (overrides[j].appearance == entry.appearance && overrides[j].variant == entry.variant && overrides[j].role == entry.role);
        if (repeated) { reject("role \"" + entry.role + "\" of " + entry.appearance + " / " + entry.variant.name + " is overridden twice"); continue; }
        if (std::none_of(affected.begin(), affected.end(), [&](const auto& pair) { return pair.first == appearance && pair.second == entry.variant; }))
            affected.emplace_back(appearance, entry.variant);
    }
    if (problems.empty()) {
        for (const auto& [appearance, variant] : affected) {
            const AppearanceCalls calls(*appearance, *this);
            const auto name = calls.name();
            auto failures = detail::paletteContrastFailures(applyOverrides(calls.palette(variant), overrides, name, variant));
            for (const auto& failure : failures) {
                char numbers[64];
                std::snprintf(numbers, sizeof numbers, "%.2f:1 (needs %.1f:1)", std::floor(failure.ratio * 100) / 100, failure.required);
                reject(std::string(name) + " / " + variant.name + ": " + failure.pair + " contrast " + numbers);
            }
        }
    }
    if (!problems.empty()) return rejectUsage("Ui::setPaletteOverrides", u"Palette overrides rejected: " + problems);
    if (paletteOverrides_ != overrides) invalidateDrawings();
    paletteOverrides_ = std::move(overrides);
    if (invalidate_) invalidate_();
    return {};
}
detail::UiState::UiState(std::vector<Component> components) : components_(std::move(components)) {
    OperationScope operation(this);
    std::map<Id, bool> ids;
    components_.readInOrder([&](const Component& component) {
        (void)detail::componentType(component.kind);
        if (detail::componentType(component.kind).requiresTypedCreation()) throw std::invalid_argument("Component requires typed creation");
        if (component.id.empty() || !ids.emplace(component.id, true).second)
            throw std::invalid_argument("Component IDs must be nonempty and unique");
        if (!validTextFlow(component)) throw std::invalid_argument("Invalid text alignment or spacing");
        detail::componentType(component.kind).adopt(component);
    });
    components_.readInOrder([&](const Component& component) {
        if (!component.target.empty() && (!detail::componentType(component.kind).canTarget() || !ids.contains(component.target)))
            throw std::invalid_argument("Only labels may target, and only known components");
    });
    // Only after every component is accepted: a refused construction leaves no subscription behind.
    components_.readInOrder([&](const Component& component) {
        components_.find(component.id)->state = detail::componentType(component.kind).createState(component);
    });
}
bool detail::UiState::drawsFocusIndicator(const ComponentSnapshot& semantics) const {
    if (presentation_.focusIndicator == FocusIndicatorMode::never) return false;
    return semantics.focused && (focusIndicatorVisible() || componentType(semantics.kind).focusAlwaysVisible(semantics));
}
detail::UiState::~UiState() {
    lifetime_.reset();
    components_.expireLifetimes();  // every handle expires before any unsubscribe
    for (auto& disconnect : deferredDisconnects_) disconnect();
    while (auto state = components_.nextTeardownState()) state->unsubscribe();
}
std::optional<detail::PopupParts> detail::UiState::popupParts(std::string_view id) {
    auto* component = find(id);
    if (!component) return std::nullopt;
    return componentType(component->kind).popup(ComponentRead(*this, *component));
}
std::optional<detail::PopupParts> detail::UiState::popupParts(const Placement& source) {
    if (retiredComponent(source.component) || !popupOpen(source.id)) return std::nullopt;
    return popupParts(source.id);
}
bool detail::UiState::settlePopup(const Placement& source, std::uint64_t revision, const PopupParts& expected,
                                  int offset, ScrollRegion* region) {
    if (revision != popupRevision_ || retiredComponent(source.component) || !popupOpen(source.id)) return false;
    auto* component = find(source.id);
    if (!component) return false;
    ComponentWrite write(*this, *component);
    return componentType(component->kind).settlePopup(write, expected, offset, region);
}
bool detail::UiState::ownsPopupScroll(const Placement& source, const ScrollRegion& region) {
    if (source.component != region.component || retiredComponent(source.component) || !popupOpen(source.id)) return false;
    auto* component = find(source.id);
    if (!component) return false;
    return componentType(component->kind).ownsPopupScroll(ComponentRead(*this, *component), region);
}
void detail::UiState::closePopup() {
    OperationScope operation(this);
    if (popupSource_.empty()) return;
    if (auto* component = find(popupSource_)) {
        ComponentWrite write(*this, *component);
        const auto& type = componentType(component->kind);
        cleanUpInstance(write, "closePopup", [&](ComponentWrite::Instance& instance) {
            type.clearPopupCandidate(instance);
        });
    }
    popupSource_.clear();
    if (invalidate_) invalidate_();
}
bool detail::UiState::motionEnabled() const {
    return animations_.hasTimeSource() && motionPreference() == MotionPreference::noPreference && !windowHidden_;
}
void detail::UiState::finishAnimations() {
    const bool wasRunning = animationRunning();
    animations_.finishAll();
    if (wasRunning && invalidate_) invalidate_();  // draw the landed frame
}
MotionPreference detail::UiState::motionPreference() const {
    return presentation_.motion == Motion::off ? MotionPreference::off : systemMotion_;
}
Result detail::UiState::effectiveMotionChanged(MotionPreference previous) {
    const auto current = motionPreference();
    if (previous == current) return {};
    invalidateDrawings();
    if (current != MotionPreference::noPreference) finishAnimations();
    if (auto callback = motionChanged_) {
        OperationScope scope(this);
        if (stopped()) return {Status::failed, {}};
        if (!callApplication(Stop{"effectiveMotionChanged: notify"}, std::array<bool*, 0>{},
                             [&] { (*callback)(current); }))
            return {Status::failed, u"Motion preference notification failed"};
    }
    return stopped() ? Result{Status::failed, {}} : Result{};
}
Result detail::UiState::setSystemMotion(MotionPreference preference) {
    if (stopped()) return {Status::failed, {}};
    const auto previous = motionPreference();
    systemMotion_ = preference;
    if (previous == motionPreference()) return {};
    if (auto r = effectiveMotionChanged(previous); !r) return r;
    invalidate();
    return {};
}
Result detail::UiState::onMotionPreferenceChange(std::function<void(MotionPreference)> callback) {
    if (auto r = creationAccess(); !r) return r;
    motionChanged_ = callback ? std::make_shared<decltype(callback)>(std::move(callback)) : nullptr;
    return {};
}
Result detail::UiState::simulateSystemMotion(MotionPreference preference) {
    if (auto r = creationAccess(); !r) return r;
    if (hostClaimed_.test()) return {Status::notSupported, u"Desktop supplies the system motion preference"};
    if (preference != MotionPreference::noPreference && preference != MotionPreference::reduce &&
        preference != MotionPreference::off) return rejectUsage("Ui::simulateSystemMotion", u"Invalid system motion preference");
    return setSystemMotion(preference);
}
void detail::UiState::setWindowHidden(bool hidden) {
    const bool restored = windowHidden_ && !hidden;
    windowHidden_ = hidden;
    if (!motionEnabled()) finishAnimations();
    // A redraw requested before the window hid was never painted, and requestRedraw only asks once: ask again here.
    if (restored && drawingsPending()) invalidate();
}
Result detail::UiState::advanceFrameTime(FrameClock::duration advance, bool testingTimers,
                                         const HostClaim* testingHost) {
    if (auto r = mutationAccess(); !r) return r;
    if (dispatchingFrames_) return {Status::busy, u"Frame in progress"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (hostClaimed_.test() && (!testingHost || testingHost->status() != Status::ok || &testingHost->state() != this))
        return {Status::notSupported, u"Desktop supplies frames"};
    if (advance < FrameClock::duration::zero() || advance > FrameClock::time_point::max() - frameTime_)
        return {Status::invalidValue, u"Frame advance must be nonnegative and representable"};
    if (testingTimers && !tooltipClock_) {
        tooltipClock([this] {
            return static_cast<std::uint64_t>(std::chrono::floor<std::chrono::milliseconds>(frameTime_.time_since_epoch()).count());
        });
        windowActive(true);
        if (stopped()) return {Status::failed, u"UI is stopped"};
    }
    frameTime_ += advance;
    animationTime([this] { return frameTime_; });
    if (testingTimers) {
        refreshTooltips();
        if (stopped()) return {Status::failed, u"UI is stopped"};
    }
    return {};
}
Result detail::UiState::simulateFrame(FrameClock::duration advance) {
    if (auto r = advanceFrameTime(advance); !r) {
        if (r.status == Status::invalidValue) return rejectUsage("Ui::simulateFrame", r.message);
        return r;
    }
    return dispatchFrames();
}
bool detail::UiState::animationRunning() const {
    return components_.anyById([&](const Id& id, const ComponentStore::Record&) {
        return sliderTransitionLive(id);
    });
}
Query<bool> detail::UiState::animating() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread", std::nullopt};
    if (stopped()) return {Status::failed, u"UI is stopped", std::nullopt};
    return {Status::ok, {}, animationRunning() || framesReady()};
}
ComponentHandle detail::UiState::typedHandle(const Component& component) {
    return componentType(component.kind).handle(HandleIssuer(*this, component.id));
}
ComponentHandle detail::UiState::layoutHandle(std::string_view id) {
    OperationScope operation(this);
    auto component = find(id);
    if (!component) return {};
    return typedHandle(*component);
}

std::optional<Id> detail::UiState::layoutId(const ComponentHandle& handle) const {
    return std::visit([this](const auto& item) -> std::optional<Id> {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::monostate>) return std::nullopt;
        else return item.ui_ == this && components_.matches(item.id_, item.lifetime_) ? std::optional<Id>(item.id_) : std::nullopt;
    }, handle);
}
bool detail::UiState::retiredComponent(const ComponentHandle& handle) const {
    return std::visit([this](const auto& h) {
        if constexpr (std::is_same_v<std::decay_t<decltype(h)>, std::monostate>) return false;
        else return h.ui_ != this || !components_.matches(h.id_, h.lifetime_) || removalPending(h.id_);
    }, handle);
}
Result detail::UiState::planTooltip(const ComponentHandle& source, const std::u16string& text, Id& sourceId) const {
    auto id = layoutId(source);
    if (!id || !find(*id) || removalPending(*id))
        return {Status::invalidValue, u"source must identify a live component in this UI"};
    if (text.empty()) return {Status::invalidValue, u"text must not be empty"};
    if (tooltips_.contains(*id)) return {Status::invalidValue, u"source already has a tooltip"};
    sourceId = *id;
    return {};
}
// Runs inside the creation's operation, after planTooltip (UiState::createValidated).
TooltipHandle detail::UiState::addTooltip(const ComponentHandle& source, std::u16string text, unsigned delayMs, const Id& sourceId) {
    auto sourceLifetime = std::visit([](const auto& h) -> std::weak_ptr<void> {
        if constexpr (std::is_same_v<std::decay_t<decltype(h)>, std::monostate>) return {};
        else return h.lifetime_;
    }, source);
    tooltips_.emplace(sourceId, TooltipState{std::move(text), delayMs});
    refreshTooltips();
    return TooltipHandle(this, sourceLifetime, sourceId);
}
void detail::UiState::refreshTooltips() {
    OperationScope operation(this);
    if (rendererFailed_ || tooltipPausedAt_) return;
    if (tooltipClock_) tooltipNow_ = tooltipClock_();
    bool changed = false;
    for (auto& [id, tip] : tooltips_) {
        auto visible = visibility_.find(id);
        bool onScreen = !hasFrameVisibility_ || (visible != visibility_.end() && visible->second);
        bool eligible = onScreen && windowActive_ && !modal_ && ((focus_ == id && keyboardFocusCues()) || tooltipHover_ == id) && bool(available(id));
        if (eligible != tip.eligible) {
            tip.eligible = eligible;
            tip.visible = false;
            tip.dismissed = false;
            if (eligible) tip.deadline = tooltipNow_ + tip.delayMs;
            changed = true;
        }
        if (eligible && !tip.dismissed && !tip.visible && tooltipNow_ >= tip.deadline) {
            tip.visible = true; changed = true;
        }
    }
    if (changed && invalidate_) invalidate_();
}
detail::HostClaim::HostClaim(Ui& ui) : state_(&access(ui)), lifetime_(state_->lifetime_) {
    if (state_->hostClaimed_.test_and_set(std::memory_order_acquire)) state_ = nullptr;
}
detail::HostClaim::~HostClaim() {
    try {
        release();
    } catch (...) {
        // A failed reset leaves the claim held and the UI unsafe to reuse.
        if (state_->stopped()) std::terminate();
        state_->stop(StopReasonKind::internalError, "host attachment rollback", std::current_exception());
        state_->hostClaimed_.clear(std::memory_order_release);
    }
}
void detail::HostClaim::release() {
    if (!state_ || lifetime_.expired()) return;
    state_->resetHost();
    state_->hostClaimed_.clear(std::memory_order_release);
    state_ = nullptr;
}
void detail::HostClaim::stop(StopReasonKind kind, std::string_view where, std::exception_ptr exception) noexcept {
    state_->stop(kind, where, exception);
}
void detail::UiState::resetHost() {
    onUsageDiagnostic({});
    drawingUsageDiagnostics_.clear();
    onInvalidate({});
    onRelayout({});
    onSemanticPending({});
    onReveal({});
    onPresentation({});
    beforeFocus({});
    setClipboard(nullptr);
    setAsyncClipboard(nullptr);
    bindAppearance(nullptr);
    scheduleFrames = {};
    animationTime({});
    tooltipClock({});
    setClickClock({});
    rendererFailed(false);
    compositionCancel();
    cancelInput();
    clickRun_ = {};
    clickSettings_ = {};
    textScrolls_.clear();
    visibility_.clear();
    hasFrameVisibility_ = false;
    tooltipNow_ = 0;
    tooltipHover_.clear();
    tooltipPausedAt_.reset();
    keyboardCues_ = false;
    hoverClear();
    windowActive(false);
    setWindowHidden(false);
    setSystemKeyboardCues(false);
    setSystemMotion(MotionPreference::noPreference);
}
void detail::UiState::rendererFailed(bool failed) {
    if (rendererFailed_ == failed) return;
    if (failed) {
        pendingClipboard_.reset();
        closeMenu();
        if (tooltipClock_ && !tooltipPausedAt_) tooltipPausedAt_ = tooltipClock_();
        rendererFailed_ = true;
        return;
    }
    rendererFailed_ = false;
    if (windowActive_) resumeTooltipClock();
}
void detail::UiState::resumeTooltipClock() {
    if (tooltipPausedAt_ && tooltipClock_) {
        auto now = tooltipClock_();
        auto elapsed = now >= *tooltipPausedAt_ ? now - *tooltipPausedAt_ : 0;
        for (auto& [id, tip] : tooltips_) if (tip.eligible && !tip.visible && !tip.dismissed) tip.deadline += elapsed;
        tooltipNow_ = now;
    }
    tooltipPausedAt_.reset();
}
void detail::UiState::frameVisibility(std::map<Id, bool, std::less<>> visibility) {
    visibility_ = std::move(visibility);
    hasFrameVisibility_ = true;
    refreshTooltips();
}
void detail::UiState::scrolled() {
    OperationScope operation(this);
    closePopup();
    closeMenu();
    if (tooltipClock_) tooltipNow_ = tooltipClock_();
    bool changed = false;
    for (auto& [id, tip] : tooltips_) {
        if (!tip.eligible || tip.dismissed) continue;
        tip.visible = false;
        tip.deadline = tooltipNow_ + tip.delayMs;
        changed = true;
    }
    if (changed && invalidate_) invalidate_();
}
std::optional<std::uint64_t> detail::UiState::tooltipDeadline() const {
    if (tooltipPausedAt_) return std::nullopt;
    std::optional<std::uint64_t> deadline;
    for (const auto& [id, tip] : tooltips_) {
        if (tip.eligible && !tip.visible && !tip.dismissed && (!deadline || tip.deadline < *deadline))
            deadline = tip.deadline;
    }
    return deadline;
}
const std::u16string* detail::UiState::tooltipText(std::string_view id) const {
    if (!windowActive_ && !rendererFailed_) return nullptr;
    auto it = tooltips_.find(id);
    return it != tooltips_.end() && it->second.visible ? &it->second.text : nullptr;
}
void detail::UiState::tooltipTime(std::uint64_t now) {
    OperationScope operation(this);
    tooltipNow_ = now;
    refreshTooltips();
}
void detail::UiState::tooltipHover(std::string_view id) {
    OperationScope operation(this);
    if (tooltipHover_ == id) return;
    tooltipHover_ = Id(id);
    if (auto it = tooltips_.find(tooltipHover_); it != tooltips_.end() && it->second.dismissed) {
        it->second.eligible = false;
        it->second.dismissed = false;
    }
    refreshTooltips();
}
void detail::UiState::windowActive(bool active) {
    OperationScope operation(this);
    if (windowActive_ == active) return;
    windowActive_ = active;
    if (active && !rendererFailed_) resumeTooltipClock();
    if (!active) { tooltipHover_.clear(); hoverClear(); closeMenu(); }  // a menu does not outlive window activation
    refreshTooltips();
}
bool detail::UiState::hoverLocked() const {
    return hoverCapture_ || (sliderDrag_ && pointerArmed_ == sliderDrag_->id);
}
bool detail::UiState::hoverReachable(const HoverTarget& target) const {
    return !menuOpen() && available(target.id);  // an open context menu takes the pointer: its own row highlight is the hover
}
bool detail::UiState::hoverAdmitted(HoverTarget target) {
    if (!hoverReachable(target)) return false;
    if (!target.item) return true;
    auto semantics = describe(target.id);
    if (!semantics || !hoverReachable(target)) return false;  // a source it read may have opened a menu or disabled the component
    auto option = std::find_if(semantics->items.begin(), semantics->items.end(), [&](const auto& o) { return o.value == *target.item; });
    return option != semantics->items.end() && option->enabled;
}
void detail::UiState::hoverSet(std::optional<HoverTarget> target) {
    if (hover_ == target) return;
    hover_ = std::move(target);
    if (invalidate_) invalidate_();
}
void detail::UiState::hoverClear() {
    hoverSimulated_ = hoverCapture_ = false;
    hoverPosition_.reset();
    hoverSet(std::nullopt);
}
bool detail::UiState::hoverFollowsPointer() const {
    return windowActive_ && hoverPosition_ && !hoverSimulated_ && !hoverLocked();
}
void detail::UiState::hoverFromFrame(const Frame& frame, int x, int y) {
    const auto* hit = hitPlacement(frame, x, y);
    const auto targetId = hit && !retiredComponent(hit->component) ? hit->id : Id{};
    const auto targetHandle = hit ? hit->component : ComponentHandle{};
    const bool acceptsPointer = hit && componentType(hit->kind).acceptsPointer();
    const auto index = hit ? frame.optionAt(*hit, x, y) : std::nullopt;
    const auto position = hoverPosition_;
    const auto revision = pointerRevision_;
    tooltipHover(hit && !hit->popup ? std::string_view(targetId) : std::string_view{});
    if (!hoverFollowsPointer()) return;
    std::optional<HoverTarget> target;
    // Labels and progress bars ignore the pointer, so they are never hovered (the tooltip above still sees them).
    if (!targetId.empty() && acceptsPointer && hoverReachable({targetId, std::nullopt}) && !retiredComponent(targetHandle)) {
        target = HoverTarget{targetId, std::nullopt};
        if (index) {
            auto semantics = describe(targetId);
            // A disabled item hovers nothing: the target keeps the component without the item.
            if (semantics && *index < semantics->items.size() && semantics->items[*index].enabled)
                target->item = semantics->items[*index].value;
        }
        if (retiredComponent(targetHandle) || !hoverReachable(*target)) target.reset();
    }
    // A source read above may have simulated a hover or ended the pointer's: that came later, so it stays.
    if (!stopped() && hoverFollowsPointer() && position == hoverPosition_ && revision == pointerRevision_)
        hoverSet(std::move(target));
}
void detail::UiState::pointerOver(const Frame& frame, int x, int y, bool touch) {
    if (touch) return;
    OperationScope operation(this);
    if (windowActive_) { hoverPosition_ = {x, y}; hoverSimulated_ = false; }
    hoverFromFrame(frame, x, y);
}
void detail::UiState::pointerLeft() {
    OperationScope operation(this);
    tooltipHover({});
    hoverClear();
}
void detail::UiState::hoverCapture(std::string_view id) {
    OperationScope operation(this);
    if (!id.empty()) { hoverSimulated_ = false; hoverSet(HoverTarget{Id(id), std::nullopt}); }
    hoverCapture_ = true;
}
void detail::UiState::hoverRelease() { hoverCapture_ = false; }
void detail::UiState::hoverRefresh(const Frame& frame) {
    if (!hoverFollowsPointer()) return;
    OperationScope operation(this);
    if (!hoverFollowsPointer()) return;  // the pointer may have left during the capture
    hoverFromFrame(frame, hoverPosition_->first, hoverPosition_->second);
}
std::optional<HoverTarget> detail::UiState::hoverTarget() {
    // Admitting an item reads sources, which may change the hover: the answer is about the hover they left.
    constexpr int maxAttempts = 4;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        const auto asked = hover_;
        const bool admitted = asked && hoverAdmitted(*asked);
        if (hover_ == asked) return admitted ? asked : std::nullopt;
    }
    // A source changes it on every read. The newest item was admitted when it was hovered, so only what needs no read is
    // checked again; an item disabled since then is seen by the next query.
    return hover_ && hoverReachable(*hover_) ? hover_ : std::nullopt;
}
bool detail::UiState::hoverDrawn(std::string_view id, const OptionValue* item) {
    const auto drawnFor = [&](const std::optional<HoverTarget>& target) {
        return presentation_.hover == Hover::on && target && target->id == id && (item ? target->item == *item : !target->item);
    };
    return drawnFor(hover_) && drawnFor(hoverTarget());  // only the hovered component or item reads sources to ask
}
Query<std::optional<HoverTarget>> detail::UiState::hoverQuery() {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread", std::nullopt};
    if (stopped()) return {Status::failed, u"UI is stopped", std::nullopt};
    return {Status::ok, {}, hoverTarget()};
}
Result detail::UiState::simulateHover(std::string_view id, const std::optional<OptionValue>& item) {
    if (auto access = mutationAccess(); !access) return access;
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(id); !access) return access;
    const auto admission = [&]() -> Result {
        if (auto result = available(id); !result) return result;
        if (menuOpen()) return {Status::blockedByModal, u"A context menu is open"};
        if (hoverLocked()) return {Status::busy, u"A pointer drag holds the hover"};
        return {};
    };
    if (auto access = admission(); !access) return access;
    if (item) {
        auto semantics = describe(id, true);
        if (stopped()) return {Status::failed, u"UI is stopped"};
        if (!semantics) return {Status::notFound, u"Component no longer exists"};
        if (auto access = admission(); !access) return access;
        auto option = std::find_if(semantics->items.begin(), semantics->items.end(), [&](const auto& o) { return o.value == *item; });
        if (option == semantics->items.end()) return {Status::notFound, u"Item no longer exists"};
        if (!option->enabled) return {Status::disabled, u"Action is disabled"};
    }
    const auto* component = find(id);
    hoverSimulated_ = true;
    hoverSet(HoverTarget{component->id, item});
    // An item of an open dropdown lives in its popup, which never starts a tooltip.
    tooltipHover(item && componentType(component->kind).opensPopup() ? std::string_view{} : std::string_view(component->id));
    return {};
}
Result detail::UiState::clearSimulatedHover() {
    OperationScope operation(this);
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (!hoverSimulated_) return {};
    hoverSimulated_ = false;
    hoverSet(std::nullopt);
    tooltipHover({});
    return {};
}
Query<bool> TooltipHandle::visible() const {
    return detail::UiState::operate(*this, [&]() -> Query<bool> {
        if (auto r = ui_->configurationAccess(id_, true); !r) return {r.status, r.message, std::nullopt};
        auto it = ui_->tooltips_.find(id_);
        if (it == ui_->tooltips_.end()) return {Status::notFound, u"Tooltip no longer exists", std::nullopt};
        return {Status::ok, {}, it->second.visible && (ui_->windowActive_ || ui_->rendererFailed_)};
    }, detail::UiState::uiGone);
}
std::optional<std::string_view> detail::UiState::dialogFor(std::string_view id) const {
    for (const auto& [key, dialog] : dialogs_)
        if (std::find(dialog.members.begin(), dialog.members.end(), id) != dialog.members.end()) return key;
    return std::nullopt;
}
bool detail::UiState::dialogMember(std::string_view id) const {
    return dialogFor(id).has_value();
}
Result detail::UiState::planDialog(const std::vector<ComponentHandle>& members, const ComponentHandle& initial,
                                   const ButtonHandle& fallback, const std::function<void(bool)>& result,
                                   const std::optional<LabelHandle>& name, DialogPlan& plan) const {
    const auto refuse = [](std::u16string_view message) { return Result{Status::invalidValue, std::u16string(message)}; };
    auto first = layoutId(initial), backup = layoutId(fallback);
    if (!first || !find(*first) || removalPending(*first) || !componentType(find(*first)->kind).canFocus())
        return refuse(u"initial must identify a live focusable component in this UI");
    if (!backup || !find(*backup) || removalPending(*backup))
        return refuse(u"fallback must identify a live button in this UI");
    if (!result) return refuse(u"result callback is required");
    if (members.empty()) return refuse(u"members must contain at least one component");
    std::set<Id> unique;
    for (const auto& member : members) {
        auto item = layoutId(member);
        if (!item || !find(*item) || removalPending(*item) || pageMembers_.contains(*item) || dialogMember(*item) || !unique.insert(*item).second)
            return refuse(u"members must be distinct live components in this UI and belong to no page or dialog");
    }
    if (!unique.contains(*first)) return refuse(u"initial must be a dialog member");
    if (unique.contains(*backup)) return refuse(u"fallback must be outside the dialog members");
    auto nameId = name ? layoutId(*name) : std::optional<Id>{};
    if (name && (!nameId || !unique.contains(*nameId))) return refuse(u"name must identify a member label");
    plan.initial = *first;
    plan.fallback = *backup;
    plan.members.assign(unique.begin(), unique.end());
    plan.nameLabel = std::move(nameId);
    return {};
}
// Runs inside the creation's operation, after planDialog (UiState::createValidated).
DialogHandle detail::UiState::addDialog(std::string id, DialogPlan plan, std::function<void(bool)> result) {
    DialogState dialog;
    dialog.members = std::move(plan.members);
    dialog.initial = std::move(plan.initial);
    dialog.fallback = std::move(plan.fallback);
    dialog.result = shareForReplacement(std::move(result));
    if (plan.nameLabel) dialog.nameLabel = *plan.nameLabel;
    for (const auto& member : dialog.members) find(member)->page = "dialog";
    dialogs_.emplace(id, std::move(dialog));
    return DialogHandle(this, lifetime_, std::move(id));
}
Result detail::UiState::openDialog(const Id& id, const ComponentHandle* opener) {
    OperationScope operation(this);
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (!dialogs_.contains(id)) return {Status::notFound, u"Dialog not found"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    if (modal_ || dialogTransitioning_) return {Status::busy, u"Dialog already open or transitioning"};
    Id source = focus_;
    if (opener) {
        auto selected = layoutId(*opener);
        if (!selected) return {Status::notFound, u"Invalid opener"};
        if (auto r = available(*selected); !r) return r;
        source = *selected;
    }
    Id initial;
    {
        auto& dialog = dialogs_.at(id);
        initial = dialog.initial;
        if (source.empty()) source = dialog.fallback;
    }
    const auto initialEnabled = [&](const Component& component) -> Result {
        if (!component.enabled) return {Status::disabled, u"Initial focus is unavailable"};
        return {};
    };
    const auto identity = [&]() -> std::optional<ComponentIdentity> {
        if (const auto* component = find(initial)) return identityOf(*component);
        return std::nullopt;
    }();
    if (!identity) return {Status::disabled, u"Initial focus is unavailable"};
    if (auto r = withComponentRead(*identity, "openDialog: initial", initialEnabled); !r) return r;
    dialogTransitioning_ = true;
    struct Guard { bool& flag; ~Guard() { flag = false; } } guard{dialogTransitioning_};
    {
        auto& dialog = dialogs_.at(id);
        dialog.opener = std::move(source);
        dialog.scroll = {};  // each opening starts at the top of the content
        ++dialogRevision_;
    }
    if (auto r = moveFocus(initial, true); !r) return r;
    if (auto r = withComponentRead(*identity, "openDialog: resume initial", initialEnabled); !r) return r;
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    activeDialog_ = id;
    modal(true);
    if (invalidate_) invalidate_();
    return {};
}
Result detail::UiState::settleDialog(const Id& id, bool confirmed) {
    const Id dialogId(id);
    OperationScope operation(this);
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (!dialogs_.contains(dialogId)) return {Status::notFound, u"Dialog not found"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    if (!modal_ || activeDialog_ != dialogId) return {Status::hidden, u"Dialog is not open"};
    if (dialogTransitioning_) return {Status::busy, u"Dialog is transitioning"};
    dialogTransitioning_ = true;
    struct Guard { bool& flag; ~Guard() { flag = false; } } guard{dialogTransitioning_};
    modal(false); activeDialog_.clear();
    Id next;
    std::shared_ptr<std::function<void(bool)>> result;
    {
        auto& dialog = dialogs_.at(dialogId);
        const auto source = std::exchange(dialog.opener, {});
        const auto* target = find(source);
        if (!target || !focusable(*target)) target = find(dialog.fallback);
        if (target && focusable(*target)) next = target->id;
        result = dialog.result;
    }
    moveFocus(std::move(next));
    if (stopped()) return {Status::failed, {}};
    // Keep the transition active through result delivery.
    if (!callApplication(Stop{"settleDialog: result callback"}, std::array<bool*, 0>{},
                         retainApplication(std::move(result), confirmed)))
        return {Status::failed, u"Dialog result failed"};
    if (invalidate_) invalidate_();
    return {};
}
Result DialogHandle::open(ComponentHandle opener) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->openDialog(id_, &opener); }, detail::UiState::uiGone);
}
Result DialogHandle::open() const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->openDialog(id_, nullptr); }, detail::UiState::uiGone);
}
Result DialogHandle::settle(bool confirmed) const {
    return detail::UiState::operate(*this, [&]() -> Result { return ui_->settleDialog(id_, confirmed); }, detail::UiState::uiGone);
}
Query<bool> DialogHandle::isOpen() const {
    return detail::UiState::operate(*this, [&]() -> Query<bool> {
        auto it = ui_->dialogs_.find(id_);
        if (it == ui_->dialogs_.end()) return {Status::notFound, u"Dialog not found", std::nullopt};
        if (auto r = ui_->configurationAccess(it->second.initial, true); !r) return {r.status, r.message, std::nullopt};
        return {Status::ok, {}, ui_->modal_ && ui_->activeDialog_ == id_};
    }, detail::UiState::uiGone);
}
Result detail::UiState::focusError(const ComponentIdentity& identity) {
    OperationScope operation(this);
    const auto& id = identity.id_;
    if (auto access = componentAdmission(id, &identity.lifetime_); !access) return access;
    if (auto member = pageMembers_.find(id); member != pageMembers_.end()) {
        const auto* record = find(member->second.first);
        if (!record) throw std::logic_error("Component has no pages");
        const auto owner = identityOf(*record);
        std::optional<OptionValue> page;
        if (auto access = inspectOriginalInstance(owner, "focusError: page", [&](const ComponentRead::Instance& instance, bool) -> Result {
                page.emplace(PageModule::value(instance, member->second.second));
                return {};
            }); !access) return access;
        if (auto result = runOperation(owner, CallChannel::semantic, PageModule::activate(*page, {})); !result)
            return result;
    }
    if (auto access = componentAdmission(id, &identity.lifetime_); !access) return access;
    return focus(id);
}
Result detail::UiState::writingSupport(const Component& component) {
    if (component.verticalDigits < 0 || component.verticalDigits > maxVerticalDigits)
        return {Status::invalidValue, u"verticalDigits must be between 0 and 3"};
    if (!detail::componentType(component.kind).supportsVerticalWriting() && component.writingMode == WritingMode::vertical)
        return {Status::invalidValue, u"writingMode can be vertical only for labels"};
    return {};
}

Result detail::UiState::configurationAccess(std::string_view id, bool readOnly) const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (auto admission = componentAdmission(id); !admission) return admission;
    if (rendererFailed_ && !readOnly) return {Status::rendererFailed, u"Renderer failed"};
    return {};
}
Result detail::UiState::connectConfirmation(ButtonHandle button, std::vector<ConfirmField> fields,
        std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit) {
    if (auto access = mutationAccess(); !access) return access;
    OperationScope operation(this, true);
    std::set<Id> members;
    if (auto result = operation.beginValidated(button.id_, [&]() -> Result {
        if (button.ui_ != this || button.lifetime_.expired() || !submit || fields.empty())
            return rejectUsage("Ui::connectConfirmation", u"Provide a live button from this UI, at least one field and a submit callback");
        if (auto r = configurationAccess(button.id_); !r) return r;
        if (actions_.contains(button.id_))
            return rejectUsage("Ui::connectConfirmation", u"Confirmation button already has an action", button.id_);
        members.clear();
        for (const auto& member : fields) {
            bool valid = std::visit([&](const auto& h) {
                if (h.ui_ != this || h.lifetime_.expired() || removalPending(h.id_) || !members.insert(h.id_).second) return false;
                if (!components_.matches(h.id_, h.lifetime_)) return false;
                const auto borrow = borrowComponent("connectConfirmation: check field");
                const ComponentRead::Instance instance(components_.find(h.id_)->state.get());
                const auto* state = instance.state<FieldInstance<ConnectionOf<std::decay_t<decltype(h)>>>>();
                return state && state->connection.joinable(confirmationGroups_.hasMember(h.id_));
            }, member);
            if (!valid) return rejectUsage("Ui::connectConfirmation", u"Confirmation fields must be distinct, connected and ungrouped", button.id_);
        }
        return {};
    }); !result) return result;
    ConfirmationGroups::Members ordered;
    ordered.reserve(fields.size());
    for (auto& field : fields) {
        const auto id = std::visit([](const auto& handle) { return handle.id_; }, field);
        ordered.push_back({id, std::move(field)});
    }
    confirmationGroups_.add(button.id_, button, std::move(ordered));
    bind(button.id_, [this, button, submit = std::move(submit)] {
        constexpr auto site = "connectConfirmation: submit";
        const auto identityOfMember = [](const ConfirmationMember& member) {
            return std::visit([](const auto& handle) {
                return ComponentIdentity(handle.id_, handle.lifetime_);
            }, member.field);
        };
        // The source installation each batch member was submitted from, in batch order.
        std::vector<std::shared_ptr<const void>> installations;
        const auto batch = confirmationGroups_.snapshot(button.id_, button,
            [&](const ConfirmationMember& member) -> std::optional<ConfirmFieldChange> {
                std::optional<ConfirmFieldChange> change;
                std::shared_ptr<const void> installation;
                const auto identity = identityOfMember(member);
                if (!componentAdmission(identity.id_, &identity.lifetime_)) return change;
                inspectOriginalInstance(identity, site, [&](const ComponentRead::Instance& instance, bool) -> Result {
                    change = std::visit([&](const auto& handle) {
                        const auto& field = detail::fieldAt<std::decay_t<decltype(handle)>>(instance);
                        installation = field.source.installation();
                        return field.draftChange(handle);
                    }, member.field);
                    return {};
                });
                if (change) installations.push_back(std::move(installation));
                return change;
            });
        if (batch.members.empty()) return Result{};

        // Each member's identity and flag access are resolved here, so that clearing the flags cannot throw.
        struct Flag {
            ComponentIdentity identity;
            bool (*mark)(ComponentWrite::Instance&, bool submitting) noexcept;  // false: the instance has no such state
        };
        std::vector<Flag> flags;
        flags.reserve(batch.members.size());
        for (const auto& member : batch.members) {
            flags.push_back({identityOfMember(member), std::visit([](const auto& handle) {
                using Connection = ConnectionOf<std::decay_t<decltype(handle)>>;
                return +[](ComponentWrite::Instance& instance, bool submitting) noexcept {
                    auto* state = instance.state<FieldInstance<Connection>>();
                    if (state) state->connection.submitting = submitting;
                    return state != nullptr;
                };
            }, member.field)});
        }

        const auto answer = [&] {
            struct Finish {
                UiState& ui;
                const std::vector<Flag>& flags;
                std::string_view site;
                ~Finish() {
                    for (const auto& flag : flags)
                        ui.cleanUpInstance(flag.identity, site, [&](ComponentWrite::Instance& instance) {
                            flag.mark(instance, false);
                        });
                }
            } finish{*this, flags, site};
            for (const auto& flag : flags)
                cleanUpInstance(flag.identity, site, [&](ComponentWrite::Instance& instance) {
                    if (!flag.mark(instance, true)) throw std::logic_error("Component has no field state");
                });
            return callApplication(Stop{site}, std::array<bool*, 0>{}, [&] { return submit(batch.changes); });
        }();
        if (!answer || stopped()) return Result{Status::failed, {}};
        // A result belongs to the source it was submitted from. A member pending removal is left to the admission
        // checks below.
        const auto sourceReplaced = [&](const ConfirmationMember& member) {
            const auto identity = identityOfMember(member);
            if (!componentAdmission(identity.id_, &identity.lifetime_)) return false;
            const auto& submitted = installations[static_cast<std::size_t>(&member - batch.members.data())];
            bool replaced = false;
            inspectOriginalInstance(identity, site, [&](const ComponentRead::Instance& instance, bool) -> Result {
                replaced = std::visit([&](const auto& handle) {
                    return detail::fieldAt<std::decay_t<decltype(handle)>>(instance).source.installation() != submitted;
                }, member.field);
                return {};
            });
            return replaced;
        };
        batch.complete(*answer, sourceReplaced,
            [&](const ConfirmationMember& member, const ConfirmFieldChange& change) {
                const auto identity = identityOfMember(member);
                if (!componentAdmission(identity.id_, &identity.lifetime_)) return;
                ComponentWrite write(*this, *find(identity.id_));
                if (write.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                        std::visit([&](const auto& handle) {
                            detail::fieldAt<std::decay_t<decltype(handle)>>(instance).acceptDraft(change);
                        }, member.field);
                        return {};
                    })) setError(member.id, u"");
            },
            [&](const ConfirmationMember& member, const std::u16string& message) {
                const auto identity = identityOfMember(member);
                if (componentAdmission(identity.id_, &identity.lifetime_)) setError(identity.id_, message);
            },
            [&](const ConfirmationMember& member) { focusError(identityOfMember(member)); });
        auto notification = notify();
        return notification ? answer->result : notification;
    }, StopReasonKind::internalError);
    return {};
}
// Text flow (#80): owner configuration of labels and text fields. textFlowOperation (components/module.hpp) is the one
// declaration; these say which values a component takes and keep an accepted one.
Result detail::UiState::checkTextFlow(std::string_view id, TextAlign align, const UsageError& usage) const {
    const auto* component = find(id);
    if (!supportsTextFlow(component->kind)) return {Status::notSupported, u"Only labels and text fields align their text"};
    if (!validTextAlign(align)) return usage(u"Unknown text alignment");
    if (!admitsTextAlign(component->kind, align)) return usage(u"Only a label can distribute its text");
    return {};
}
Result detail::UiState::checkTextFlow(std::string_view id, JustifyMethod method, const UsageError& usage) const {
    if (!supportsTextFlow(find(id)->kind)) return {Status::notSupported, u"Only labels and text fields justify their text"};
    if (!validJustifyMethod(method)) return usage(u"Unknown justification method");
    return {};
}
Result detail::UiState::checkTextFlow(std::string_view id, double multiple, const UsageError& usage) const {
    if (!supportsTextFlow(find(id)->kind)) return {Status::notSupported, u"Only labels and text fields have line spacing"};
    if (!validLineSpacing(multiple)) return usage(u"Line spacing is 1.0 to 3.0 times the line height");
    return {};
}
Result detail::UiState::checkTextFlow(std::string_view id, int dip, const UsageError& usage) const {
    if (!supportsTextFlow(find(id)->kind)) return {Status::notSupported, u"Only labels and text fields have paragraph spacing"};
    if (!validParagraphSpacing(dip)) return usage(u"Paragraph spacing is 0 to 48 DIP");
    return {};
}
template <class Value> void detail::UiState::storeTextFlowValue(std::string_view id, Value ComponentConfig::*property, Value value) {
    find(id)->*property = value;
    ++layoutRevision_;
    if (invalidate_) invalidate_();
}
void detail::UiState::storeTextFlow(std::string_view id, TextAlign align) { storeTextFlowValue(id, &ComponentConfig::textAlign, align); }
void detail::UiState::storeTextFlow(std::string_view id, JustifyMethod method) { storeTextFlowValue(id, &ComponentConfig::justifyMethod, method); }
void detail::UiState::storeTextFlow(std::string_view id, double multiple) { storeTextFlowValue(id, &ComponentConfig::lineSpacing, multiple); }
void detail::UiState::storeTextFlow(std::string_view id, int dip) { storeTextFlowValue(id, &ComponentConfig::paragraphSpacing, dip); }
// What every component handle's describe() answers once its lifetime has been checked.
Query<ComponentSnapshot> detail::UiState::handleDescribe(std::string_view id) {
    if (auto r = configurationAccess(id, true); !r) return {r.status, r.message, std::nullopt};
    const Id described(id);
    auto description = describe(described, true);
    if (stopped()) return {Status::failed, {}, {}};
    // A source read for the description may have removed the component.
    if (!description || removalPending(described)) return {Status::notFound, std::u16string(componentGone), std::nullopt};
    return {Status::ok, {}, std::move(description)};
}
std::optional<ComponentSnapshot> detail::UiState::describe(std::string_view requested, bool requireLive) {
    // A source read can retire the component and replace it under the same ID. Own the ID and check the original
    // lifetime before borrowing the record again.
    const Id id(requested);
    const auto* component = find(id);
    if (!component) return std::nullopt;
    const auto identity = identityOf(*component);
    const auto current = [&]() -> const Component* {
        if (stopped() || (requireLive && removalPending(id)) || !sameInstance(identity)) return nullptr;
        return find(id);
    };
    if (!current()) return std::nullopt;
    ComponentSnapshot s;
    s.id = component->id; s.kind = component->kind; s.target = component->target; s.labelKind = component->labelKind;
    s.value = text(id);
    if (!current()) return std::nullopt;

    struct RelatedLabel {
        ComponentIdentity identity;
        LabelKind kind;
        std::u16string text;
    };
    std::vector<RelatedLabel> related;
    components_.readInOrder([&](const Component& other) {
        if (other.target == id && !removalPending(other.id))
            related.push_back({identityOf(other), other.labelKind, {}});
    });
    const auto stillRelated = [&](const RelatedLabel& label) {
        if (!sameInstance(label.identity) || removalPending(label.identity.id_)) return false;
        const auto& record = *find(label.identity.id_);
        return record.target == id && record.labelKind == label.kind;
    };
    for (auto& label : related) {
        if (!stillRelated(label)) continue;
        if (label.kind == LabelKind::name || label.kind == LabelKind::description)
            label.text = text(label.identity.id_);
        if (!current()) return std::nullopt;
    }

    component = current();
    const bool readOnly = component->readOnly;
    s.readOnly = readOnly;
    // A type description can also read application data.
    componentType(component->kind).describe(ComponentRead(*this, *component), s);
    component = current();
    if (!component) return std::nullopt;
    s.enabled = component->enabled;
    if (s.readOnly == readOnly) s.readOnly = component->readOnly;
    // Labels keep the displayed name supplied by their component type.
    const bool useNameLabel = component->kind != ComponentKind::label;
    if (useNameLabel) s.name = component->label;
    for (auto& label : related) {
        if (!stillRelated(label)) continue;
        s.labels.push_back(label.identity.id_);
        if (label.kind == LabelKind::name && useNameLabel) s.name = std::move(label.text);
        else if (label.kind == LabelKind::description) s.description = std::move(label.text);
    }
    if (auto tip = tooltips_.find(id); tip != tooltips_.end()) {
        if (!s.description.empty()) s.description += u"\n";
        s.description += tip->second.text;
    }
    s.textAlign = component->textAlign; s.justifyMethod = component->justifyMethod;
    s.lineSpacing = component->lineSpacing; s.paragraphSpacing = component->paragraphSpacing;
    if (auto it = errors_.find(id); it != errors_.end()) s.error = it->second;
    s.invalid = !s.error.empty();
    const auto availability = available(id, true);
    s.visible = semanticBounds_.contains(id) && availability.status != Status::hidden;
    const auto scroll = textScrolls_.find(id);
    s.focusable = bool(availability) && (componentType(component->kind).canFocus() ||
        (scroll != textScrolls_.end() && scroll->second.maximum > 0));
    // An open context menu owns keyboard input; focus_ remembers its component for restoration.
    s.focused = focus_ == id && !menu_;
    s.executing = executing_ == id;
    s.verbs = snapshotVerbs(*component, s);
    return s;
}
std::vector<Verb> detail::UiState::snapshotVerbs(const Component& component, const ComponentSnapshot& s, bool item) {
    // `component` is held across the type's three questions: they answer from stored state and read no source, so no
    // application code runs that could move the record.
    std::vector<Verb> verbs;
    if (!s.enabled || available(component.id, true).status == Status::hidden || (modal_ && component.page != "dialog")) return verbs;
    const auto& type = componentType(component.kind);
    std::vector<Admission> admissions;
    if (s.focusable && !rendererFailed_) {
        admissions.push_back(Admission::focus);
        type.describeAdmissions(ComponentRead(*this, component), s, admissions);
    }
    type.verbs({*this, identityOf(component), s, admissions, item}, verbs);
    if (!item && type.confirmPending(ComponentRead(*this, component)) && !s.readOnly) verbs.push_back(Verb::confirm);
    return verbs;
}
std::u16string detail::UiState::text(std::string_view id) {
    if (stopped()) return {};
    const auto* component = find(id);
    if (!component) return {};
    ComponentRead read(*this, *component);
    const auto identity = identityOf(*component);
    const auto kind = component->kind;
    if (kind == ComponentKind::label) read.sourceStoppedUi_ = false;
    if (auto shown = componentType(kind).displayText(read)) return *shown;
    // An admitted label read can finish with its stored value when its source stops the UI.
    if (stopped() && !read.sourceStoppedUi_.value_or(false)) return {};
    if (!sameInstance(identity)) return {};
    return find(identity.id_)->value;
}
detail::Component* detail::UiState::find(std::string_view id) {
    return components_.find(id);
}
const detail::Component* detail::UiState::find(std::string_view id) const {
    return components_.find(id);
}
std::optional<EditSession> detail::UiState::editSnapshot(std::string_view id) {
    OperationScope operation(this);
    std::optional<EditSession> value{};
    inspectTextField(id, "editSnapshot", [&](const TextFieldState& field) -> Result {
        value = field.editing();
        return {};
    });
    return value;
}
std::optional<EditSession> detail::UiState::hostEdit(std::string_view id) {
    if (!componentAdmission(id)) return std::nullopt;
    const auto identity = identityOf(*find(id));
    {
        OperationScope operation(this);
    }
    if (!componentAdmission(identity.id_, &identity.lifetime_)) return std::nullopt;
    std::optional<EditSession> value;
    inspectOriginalInstance(identity, "hostEdit", [&](const ComponentRead::Instance& instance, bool) -> Result {
        if (const auto* field = TextFieldState::from(instance)) value = field->editing();
        return {};
    });
    return value;
}
Result detail::UiState::available(std::string_view id, bool ignoreRendererFailure) const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (auto admission = componentAdmission(id); !admission) return admission;
    const auto* component = find(id);
    if (rendererFailed_ && !ignoreRendererFailure) return {Status::rendererFailed, u"Renderer failed"};
    if (auto member = pageMembers_.find(id); member != pageMembers_.end()) {
        const auto borrow = borrowComponent("available: page");
        const auto* owner = components_.find(member->second.first);
        if (!owner) throw std::logic_error("Component has no pages");
        if (!PageModule::active(ComponentRead::Instance(owner->state.get()), member->second.second))
            return {Status::hidden, u"Page is hidden"};
    }
    if (component->page == "dialog" && (!modal_ || (dialogMember(id) && (activeDialog_.empty() || std::find(dialogs_.at(activeDialog_).members.begin(), dialogs_.at(activeDialog_).members.end(), id) == dialogs_.at(activeDialog_).members.end())))) return {Status::hidden, u"Dialog is closed"};
    if (!component->enabled) return {Status::disabled, u"Action is disabled"};
    if (modal_ && component->page != "dialog") return {Status::blockedByModal, u"Close the dialog first"};
    return {};
}
Result detail::UiState::availableOption(std::string_view id, const OptionValue& value) {
    auto result = available(id);
    if (result.status == Status::blockedByModal) {
        auto snapshot = describe(id);
        if (snapshot) {
            auto option = std::find_if(snapshot->items.begin(), snapshot->items.end(), [&](const auto& o) { return o.value == value; });
            if (option != snapshot->items.end() && !option->enabled) return {Status::disabled, {}};
        }
    }
    return result;
}
Result detail::UiState::writable(std::string_view id, std::string_view usageOperation) {
    if (auto result = available(id); !result) return result;
    bool missingWriteTiming = false;
    const auto identity = identityOf(*find(id));
    auto result = inspectOriginalInstance(identity, "writable", [&](const ComponentRead::Instance& instance, bool readOnly) -> Result {
        const auto* state = TextFieldState::from(instance);
        if (!state) return {Status::invalidValue, u"Component is not a text field"};
        if (readOnly) return {Status::readOnly, u"Field is read-only"};
        missingWriteTiming = !state->writable(confirmationGroups_.hasMember(id));
        if (!missingWriteTiming && (state->composing() || dispatching_))
            return {Status::busy, u"An operation is already in progress"};
        return {};
    });
    if (missingWriteTiming) {
        constexpr auto message = u"Connect an explicit write timing before editing";
        return usageOperation.empty() ? Result{Status::invalidValue, message} : rejectUsage(usageOperation, message, id);
    }
    return result;
}
// Every content change funnels through here so history, value mirror and notification agree.
Result detail::UiState::replaceSelection(const ComponentIdentity& identity, std::u16string_view insertion) {
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(identity.id_); !access) return access;
    if (auto access = componentAdmission(identity.id_, &identity.lifetime_); !access) return access;
    unsigned first = 0, last = 0;
    if (auto access = inspectOriginalInstance(identity, "replaceSelection", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& session = TextFieldState::from(instance)->editing();
            first = session.begin();
            last = session.end();
            return {};
        }); !access) return access;
    return replaceRange(identity, first, last, insertion, nullptr);
}
Result detail::UiState::replaceRange(const ComponentIdentity& identity, unsigned first, unsigned last,
                                    std::u16string_view insertion, const std::vector<StyleSpan>* insertedSpans) {
    std::u16string next;
    if (auto access = componentAdmission(identity.id_, &identity.lifetime_); !access) return access;
    if (auto access = inspectOriginalInstance(identity, "replaceRange", [&](const ComponentRead::Instance& instance, bool) -> Result {
            next = TextFieldState::from(instance)->editing().text;
            next.replace(first, last - first, insertion);
            return validateTextValue(identity.id_, next, {});
        }); !access) return access;
    return commitReplacement(identity, first, last, static_cast<unsigned>(insertion.size()), std::move(next), insertedSpans);
}
Result detail::UiState::validateTextValue(std::string_view id, std::u16string_view value, std::string_view usageOperation) {
    const auto& component = *find(id);
    if (validValue(component, value)) return {};
    auto digits = std::to_string(component.maxLength);
    auto message = std::u16string(component.multiline ? u"Enter valid text (up to " : u"Enter valid single-line text (up to ") +
                   std::u16string(digits.begin(), digits.end()) + u" UTF-16 code units)";
    if (!usageOperation.empty()) return rejectUsage(usageOperation, std::move(message), id);
    return {Status::invalidValue, std::move(message)};
}
Result detail::UiState::commitReplacement(const ComponentIdentity& identity, unsigned first, unsigned last, unsigned length,
                                          std::u16string next, const std::vector<StyleSpan>* insertedSpans,
                                          std::optional<Selection> undoSelection) {
    bool changed = false;
    if (auto access = componentAdmission(identity.id_, &identity.lifetime_); !access) return access;
    ComponentWrite write(*this, *find(identity.id_));
    if (auto access = write.updateInstance("commitReplacement", [&](ComponentWrite::Instance& instance) -> Result {
            auto& field = *TextFieldState::from(instance);
            changed = field.applyReplacement(first, last, length, std::move(next), insertedSpans, undoSelection);
            return {};
        }); !access) return access;
    return changed ? TextFieldState::writeDraft(write) : Result{};
}
bool detail::UiState::isRich(std::string_view id) const {
    bool value{};
    inspectTextField(id, "isRich", [&](const TextFieldState& field) -> Result {
        value = field.isRich();
        return {};
    });
    return value;
}
Result detail::UiState::richWritable(std::string_view id, std::string_view usageOperation) {
    if (auto result = available(id); !result) return result;
    if (!isRich(id)) return {Status::notSupported, u"Not a rich text field"};
    return writable(id, usageOperation);
}
Result detail::UiState::notify() {
    if (stopped()) return {Status::failed, {}};
    OperationScope operation(this);
    if (stopped()) return {Status::failed, {}};
    struct RestoreDispatch {
        bool& dispatching;
        bool previous;
        ~RestoreDispatch() { dispatching = previous; }
    } restore{dispatching_, std::exchange(dispatching_, true)};
    if (!callApplication(Stop{"notify: data update"}, std::array<bool*, 0>{}, [changed = changed_.hold()] { if (changed) (*changed)(); }))
        return {Status::failed, u"Data update failed and the UI stopped"};
    return stopped() ? Result{Status::failed, {}} : Result{};
}
// The host's text and keys are meant for what had the input when they were delivered. The capture runs application reads:
// if they removed that component, moved the input, or opened or closed a menu or popup, the input goes nowhere.
Result detail::UiState::beginHostInput(OperationScope& operation) {
    const Id target = composing_.empty() ? focus_ : composing_;
    std::optional<ComponentIdentity> identity;
    if (const auto* component = find(target)) identity.emplace(identityOf(*component));
    const auto session = textSession_;
    const auto menu = menuRevision_;
    const Id popup = popupSource_;
    const auto popupOpening = popupRevision_;
    return operation.beginRechecked([&]() -> Result {
        if (identity)
            if (auto access = componentAdmission(target, &identity->lifetime_); !access) return access;
        if (menu != menuRevision_) return {Status::notFound, u"Context menu has changed"};
        if (popup != popupSource_ || popupOpening != popupRevision_) return {Status::notFound, u"The popup has changed"};
        if (session != textSession_) return {Status::busy, u"The text input target changed"};
        return {};
    });
}
Result detail::UiState::textInput(std::u16string_view text) {
    OperationScope operation(this, true);
    if (auto access = beginHostInput(operation); !access) return access;
    if (menu_) return menuText(text);  // quick-key letters
    if (text.empty()) return {};
    // Keyboard commands handle Enter and Tab. A text event is one printable insertion.
    if (!validSingleLine(text, text.size())) return {Status::invalidValue, u"Invalid typed text"};
    if (auto result = writable(focus_); !result) return result;
    return replaceSelection(identityOf(*find(focus_)), text);
}
Query<std::u16string> pasteAsSingleLine(std::u16string_view text) noexcept {
    return detail::publicOperation(nullptr, [&] {
        return Query<std::u16string>{Status::ok, {}, detail::normalizePaste(text, u' ')};
    });
}
Query<std::u16string> pasteAsMultiLine(std::u16string_view text) noexcept {
    return detail::publicOperation(nullptr, [&] {
        return Query<std::u16string>{Status::ok, {}, detail::normalizePaste(text, u'\n')};
    });
}
bool Clipboard::write(std::u16string_view text) noexcept {
    return detail::publicOperation(nullptr, [&] { return writeText(text); });
}
bool Clipboard::writeRich(std::u16string_view text, std::string_view payload) noexcept {
    return detail::publicOperation(nullptr, [&] { return writeRichText(text, payload); });
}
Query<std::u16string> Clipboard::read() noexcept {
    return detail::publicOperation(nullptr, [&] { return readText(); });
}
Query<std::string> Clipboard::readRich() noexcept {
    return detail::publicOperation(nullptr, [&] { return readRichText(); });
}
float detail::UiState::textOffset(std::string_view id) const {
    float value{};
    inspectTextField(id, "textOffset", [&](const TextFieldState& field) -> Result {
        value = field.textOffset();
        return {};
    });
    return value;
}
std::optional<TextFieldView> detail::UiState::fieldView(std::string_view id) const {
    std::optional<TextFieldView> value{};
    inspectTextField(id, "fieldView", [&](const TextFieldState& field) -> Result {
        if (field.view()) value = *field.view();
        return {};
    });
    return value;
}
std::optional<unsigned> detail::UiState::arrangedFirstLine(std::string_view id) const {
    std::optional<unsigned> value{};
    inspectTextField(id, "arrangedFirstLine", [&](const TextFieldState& field) -> Result {
        if (field.view()) value = field.view()->first;
        return {};
    });
    return value;
}
void detail::UiState::settleLines(std::string_view id, TextFieldView& view, int textSize, int width) {
    const auto* component = find(id);
    if (!component || view.lines.empty()) return;
    ComponentWrite write(*this, *component);
    write.updateInstance("settleLines", [&](ComponentWrite::Instance& instance) -> Result {
        if (auto* state = TextFieldState::from(instance)) state->settleLines(view, textSize, width, layoutRevision_);
        return {};
    });
}
ScrollState& detail::UiState::lineScroll(const Id& id) {
    // Frame scroll regions retain the address owned by the persistent text field.
    ScrollState* scroll = nullptr;
    if (const auto* component = find(id))
        cleanUpInstance(identityOf(*component), "lineScroll", [&](ComponentWrite::Instance& instance) {
            if (auto* field = TextFieldState::from(instance)) scroll = &field->lineScroll();
        });
    if (!scroll) throw std::logic_error("Component has no field state");
    return *scroll;
}
bool detail::UiState::scrollLinesTo(std::string_view id, unsigned first) {
    const Id target(id);
    OperationScope operation(this, true);
    if (!operation.beginForComponent(target)) return false;
    const auto* component = find(target);
    if (!component) return false;
    bool changed = false;
    ComponentWrite write(*this, *component);
    write.updateInstance("scrollLinesTo", [&](ComponentWrite::Instance& instance) -> Result {
        if (auto* state = TextFieldState::from(instance)) changed = state->scrollLinesTo(first);
        return {};
    });
    if (changed && invalidate_) invalidate_();
    return changed;
}
// ---- Words, paragraphs and multi-click (#83) --------------------------------------------------
std::vector<unsigned> detail::UiState::wordUnitBoundaries(std::string_view id) const {
    std::vector<unsigned> value{};
    inspectTextField(id, "wordUnitBoundaries", [&](const TextFieldState& field) -> Result {
        value = wordUnitBounds(field.editing().text, field.words(dictionary()));
        return {};
    });
    return value;
}
std::vector<unsigned> detail::UiState::paragraphBoundaries(std::string_view id) const {
    std::vector<unsigned> value{};
    inspectTextField(id, "paragraphBoundaries", [&](const TextFieldState& field) -> Result {
        value = paragraphBounds(field.editing().text);
        return {};
    });
    return value;
}
unsigned detail::UiState::countClick(const Id& id, int x, int y) {
    if (!clickClock_) return 1;
    const std::uint64_t now = clickClock_();
    const bool continues = clickRun_.count > 0 && clickRun_.count < 3 && clickRun_.id == id && now >= clickRun_.time &&
        now - clickRun_.time <= clickSettings_.intervalMs &&
        std::abs(x - clickRun_.x) <= clickSettings_.width / 2 && std::abs(y - clickRun_.y) <= clickSettings_.height / 2;
    if (continues) { ++clickRun_.count; clickRun_.time = now; }
    else clickRun_ = {id, x, y, now, 1};
    return clickRun_.count;
}
Result detail::UiState::textPointerDown(std::string_view id, TextHit caret, unsigned cell, int x, int y, bool extend) {
    const Id target(id);
    const auto revision = pointerRevision_;
    if (auto access = available(target); !access) return access;
    const auto identity = identityOf(*find(target));
    TextIntent intent{identity};
    if (auto access = inspectTextField(target, "textPointerDown: capture", [&](const TextFieldState& field) -> Result {
            captureTextIntent(intent, field);
            return {};
        }); !access) return access;
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(target); !access) return access;
    if (revision != pointerRevision_) return {Status::busy, u"Pointer editing changed"};
    if (auto access = continueTextIntent(intent, false); !access) return access;
    const unsigned count = countClick(target, x, y);
    if (auto access = componentAdmission(target, &identity.lifetime_); !access) return access;
    if (count == 2) return doubleClick(target, cell);
    if (count == 3) return tripleClick(target, cell);
    unsigned anchor = caret.offset;
    if (extend)
        if (auto access = inspectOriginalInstance(identity, "textPointerDown: anchor", [&](const ComponentRead::Instance& instance, bool) -> Result {
                anchor = TextFieldState::from(instance)->editing().selection.anchor;
                return {};
            }); !access) return access;
    return selectPointer(target, anchor, caret.offset, caret.upstream);
}
Result detail::UiState::textPointerDrag(std::string_view id, TextHit caret, unsigned cell) {
    OperationScope operation(this);
    const auto* component = find(id);
    if (!component) return {Status::invalidValue, u"Component is not a text field"};
    const auto identity = identityOf(*component);
    unsigned anchor = 0;
    bool draggingUnit = false;
    if (auto access = inspectTextField(id, "textPointerDrag: selection", [&](const TextFieldState& field) -> Result {
            draggingUnit = field.draggingUnit();
            anchor = field.editing().selection.anchor;
            return {};
        }); !access) return access;
    if (!draggingUnit) return selectPointer(id, anchor, caret.offset, caret.upstream);
    if (auto result = available(id); !result) return result;
    if (auto access = componentAdmission(id, &identity.lifetime_); !access) return access;
    ComponentWrite write(*this, *find(id));
    return write.updateInstance("textPointerDrag: extend", [&](ComponentWrite::Instance& instance) {
        return TextFieldState::from(instance)->extendDrag(cell, dictionary());
    });
}
Query<detail::UiState::PointerSelection> detail::UiState::pointerSelection(const ComponentIdentity& identity) const {
    PointerSelection value;
    auto result = inspectOriginalInstance(identity, "pointerSelection", [&](const ComponentRead::Instance& instance, bool) -> Result {
        const auto* field = TextFieldState::from(instance);
        if (!field) return {Status::invalidValue, u"Component is not a text field"};
        const auto& session = field->editing();
        value = {session.selection, session.caretUpstream, session.composing};
        return {};
    });
    if (!result) return {result.status, std::move(result.message), {}};
    return {Status::ok, {}, value};
}
void detail::UiState::endTextDrag() {
    OperationScope operation(this);
    components_.visitById([&](const Id&, ComponentStore::Record& record) {
        cleanUpInstance(identityOf(record), "endTextDrag", [](ComponentWrite::Instance& instance) {
            if (auto* field = TextFieldState::from(instance)) field->endDrag();
        });
    });
}
Result detail::UiState::invocable(std::string_view id) const {
    if (auto result = available(id); !result) return result;
    if (dispatching_ || invoking_) return {Status::busy, u"An operation is already in progress"};
    if (components_.anyById([&](const Id&, const ComponentStore::Record& record) {
        // Like original-instance inspection, this includes pending records with live lifetimes.
        if (!record.lifetime) return false;
        const auto borrow = borrowComponent("invocable: text composition");
        const ComponentRead::Instance instance(record.state.get());
        const auto* field = TextFieldState::from(instance);
        return field && field->composing();
    })) return {Status::busy, u"Finish text composition first"};
    if (!actions_.contains(id)) return {Status::notSupported, u"Component does not support this action"};
    return {};
}
Result detail::UiState::invoke(std::string_view id) {
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(id); !access) return access;
    if (auto result = invocable(id); !result) return result;
    auto action = actions_.find(id)->second;
    executing_ = id;
    return executeBoundAction(std::move(action));
}

Result detail::UiState::invokeSemanticButton(const NodeSnapshot& snapshot) {
    const auto& id = snapshot.ref.id;
    if (const auto instance = semanticInstances_.find(id);
        instance == semanticInstances_.end() || instance->second != snapshot.instance)
        return {Status::notFound, {}};
    return publicBoundary(this, [&] {
        return runButtonInvocation(ComponentIdentity(id, componentLifetime(id)), CallChannel::semantic);
    }, "ButtonHandle::invoke");
}

Result detail::UiState::runButtonInvocation(const ComponentIdentity& identity, CallChannel channel) {
    return runOperation(identity, channel, Operation{"ButtonHandle::invoke",
        [&](UiState& ui, const UsageError&) {
            return ui.withComponentRead(identity, "ButtonHandle::invoke admission", [&](const Component& component) {
                return ui.invocable(component.id);
            });
        },
        [&](UiState& ui) -> Result {
            std::optional<BoundAction> action;
            if (auto ready = ui.withComponentWrite(identity, "ButtonHandle::invoke preparation", [&](Component& component) -> Result {
                if (auto admitted = ui.invocable(component.id); !admitted) return admitted;
                action.emplace(ui.actions_.find(component.id)->second);
                ui.executing_ = component.id;
                return {};
            }); !ready) return ready;
            // A command may rebind or retire its own button. Only its owned callable and result cross this boundary.
            return ui.executeBoundAction(std::move(*action));
        }});
}

Result detail::UiState::executeBoundAction(BoundAction action) {
    struct Reset {
        Id& executing;
        ~Reset() { executing.clear(); }
    } reset{executing_};
    auto result = callApplication(Stop{"invoke: action", action.failureKind}, std::array{&invoking_},
                                  retainApplication(std::move(action.callback)));
    if (!result) return {Status::failed, u"Action failed and the UI stopped"};
    return std::move(*result);
}
void detail::UiState::bind(Id id, Action action, StopReasonKind failureKind) {
    OperationScope operation(this);
    if (!find(id) || !action) throw std::invalid_argument("Action requires a known ID and a callback");
    actions_.insert_or_assign(std::move(id), BoundAction{shareForReplacement(std::move(action)), failureKind});
}
Result detail::UiState::focusable(const Component& component) const {
    if (auto result = available(component.id); !result) return result;
    auto scroll = textScrolls_.find(component.id);
    if (!componentType(component.kind).canFocus() && (scroll == textScrolls_.end() || scroll->second.maximum <= 0)) return {Status::notSupported, u"Label cannot receive focus"};
    return {};
}
void detail::UiState::setScrollableText(std::string id, ScrollState& state, int maximum, int lineHeight) {
    textScrolls_.insert_or_assign(std::move(id), TextScroll{&state, maximum, std::max(1, lineHeight)});
}
void detail::UiState::setVerticalScroll(const Id& id, ScrollState& state, int maximum, int columnWidth) {
    textScrolls_.insert_or_assign(id, TextScroll{&state, maximum, std::max(1, columnWidth), true});
}
void detail::UiState::clearVerticalScroll(const Id& id) {
    if (auto it = textScrolls_.find(id); it != textScrolls_.end() && it->second.horizontal) textScrolls_.erase(it);
}
std::vector<Id> detail::UiState::focusOrder() const {
    std::vector<Id> order;
    components_.readInOrder([&](const Component& component) {
        if (focusable(component)) order.push_back(component.id);
    });
    return order;
}
// The new focus is readable at once; owner notifications queue behind the one being delivered
// (ADR 0003: no direct recursion into subscribers).
Result detail::UiState::moveFocus(Id next, bool openingDialog) {
    const auto revision = focusRevision_;
    const auto identity = [&]() -> std::optional<ComponentIdentity> {
        if (const auto* destination = find(next)) return identityOf(*destination);
        return std::nullopt;
    }();
    OperationScope operation(this);
    const auto canContinue = [&]() -> Result {
        if (stopped()) return {Status::failed, {}};
        if (focusRevision_ != revision) return {Status::busy, u"Focus changed during the move"};
        if (next.empty()) return {};
        if (!identity) return {Status::notFound, std::u16string(componentGone)};
        if (auto access = componentAdmission(next, &identity->lifetime_); !access) return access;
        const auto& component = *find(next);
        // Opening a dialog places its initial focus before publishing the modal state.
        if (openingDialog) {
            if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
            if (!component.enabled) return {Status::disabled, u"Initial focus is unavailable"};
            return {};
        }
        return focusable(component);
    };
    if (auto access = canContinue(); !access) return access;
    if (next == focus_) return {};
    pendingClipboard_.reset();
    if (!composing_.empty()) {
        if (auto beforeFocus = beforeFocus_.hold()) (*beforeFocus)();
        if (auto access = canContinue(); !access) return access;
    }
    if (!popupSource_.empty() && next != popupSource_) {
        closePopup();
        if (auto access = canContinue(); !access) return access;
    }
    if (menu_ && next != menu_->target) {
        closeMenu();
        if (auto access = canContinue(); !access) return access;
    }
    keyArmed_.clear(); pointerArmed_.clear(); endSliderDrag(false);
    if (!composing_.empty()) {
        // E01 default, matching the native IME on blur: leftover preedit is committed once.
        std::u16string preedit;
        if (auto access = inspectTextField(composing_, "moveFocus: preedit", [&](const TextFieldState& field) -> Result {
                preedit = field.editing().preedit;
                return {};
            }); !access) return access;
        compositionCommit(preedit);
        // The write-back is application code: it may have removed the component that was about to take the focus.
        if (auto access = canContinue(); !access) return access;
    }
    ++textSession_;
    ++focusRevision_;
    FocusMove change{focus_, next, {}};
    if (const auto* previous = find(focus_)) change.previous = componentLifetime(previous->id);
    focus_ = std::move(next);
    const auto arrived = focusRevision_;
    const bool nested = std::exchange(notifyingFocus_, true);
    struct Reset {
        UiState& state;
        bool nested;
        ~Reset() {
            if (!nested) {
                state.pendingFocus_.clear();
                state.notifyingFocus_ = false;
            }
        }
    } reset{*this, nested};
    pendingFocus_.push_back(std::move(change));
    refreshTooltips();
    if (stopped()) return {Status::failed, {}};
    if (identity && arrived == focusRevision_ && componentAdmission(focus_, &identity->lifetime_)) {
        // The type may run application code that adds components, which moves this one: it takes what it needs of it first.
        auto* component = find(focus_);
        ComponentWrite write(*this, *component);
        if (auto result = componentType(component->kind).focusArrived(write); !result) return result;
    }
    if (nested) return stopped() ? Result{Status::failed, {}} : Result{};
    for (std::size_t i = 0; !stopped() && i < pendingFocus_.size(); ++i) {
        auto [from, to, lifetime] = pendingFocus_[i];
        if (auto it = blurCallbacks_.find(from); it != blurCallbacks_.end() && componentAdmission(from, &lifetime)) {
            auto callback = it->second;
            if (!callApplication(Stop{"moveFocus: notify"}, std::array<bool*, 0>{}, callback))
                return {Status::failed, u"Focus notification failed and the UI stopped"};
        }
        if (!stopped()) if (auto callback = focusMoved_.hold()) detail::publicOperation(this, [&] { (*callback)(from, to); });
    }
    return stopped() ? Result{Status::failed, {}} : Result{};
}
Result detail::UiState::compositionUpdate(std::u16string preedit, unsigned caret) {
    OperationScope operation(this, true);
    if (auto access = beginHostInput(operation); !access) return access;
    if (!composing_.empty()) if (auto result = available(composing_); !result) return result;
    if (composing_.empty()) {
        if (auto result = writable(focus_); !result) return result;
        pendingClipboard_.reset();
        ++textSession_;
        composing_ = focus_;
    }
    ComponentWrite write(*this, *find(composing_));
    return write.updateInstance("compositionUpdate", [&](ComponentWrite::Instance& instance) -> Result {
        TextFieldState::from(instance)->updateComposition(std::move(preedit), caret);
        return {};
    });
}
Result detail::UiState::compositionCommit(std::u16string_view text, unsigned before, unsigned after) {
    OperationScope operation(this, true);
    if (auto access = beginHostInput(operation); !access) return access;
    auto target = composing_.empty() ? focus_ : composing_;
    if (auto result = available(target); !result) return result;
    compositionCancel();
    if (!inspectTextField(target, "compositionCommit: target", [](const TextFieldState&) -> Result { return {}; }))
        return {Status::invalidValue, u"No text field can receive composition"};
    if (auto result = writable(target); !result) return result;
    if (!validSingleLine(text, text.size())) return {Status::invalidValue, u"Invalid input method text"};
    const auto identity = identityOf(*find(target));
    unsigned first = 0, last = 0;
    if (auto access = inspectOriginalInstance(identity, "compositionCommit", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& session = TextFieldState::from(instance)->editing();
            if (before > session.begin() || after > session.text.size() - session.end())
                return {Status::invalidValue, u"Input method replacement exceeds the surrounding text"};
            first = session.begin() - before;
            last = session.end() + after;
            return {};
        }); !access) return access;
    if (text.empty() && !before && !after) return {};
    return replaceRange(identity, first, last, text, nullptr);
}
Result detail::UiState::compositionCancel() {
    OperationScope operation(this);
    if (composing_.empty()) return {};
    if (const auto* component = find(composing_)) {
        cleanUpInstance(identityOf(*component), "compositionCancel", [](ComponentWrite::Instance& instance) {
            if (auto* field = TextFieldState::from(instance)) field->cancelComposition();
        });
    }
    composing_.clear();
    return {};
}
Result detail::UiState::focus(std::string_view id) {
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(id); !access) return access;
    const auto* component = find(id);
    if (auto result = available(id); !result) return result;
    if (auto result = focusable(*component); !result) return result;
    refreshTooltips();
    return moveFocus(component->id);
}
Result detail::UiState::addShortcut(Shortcut chord, ButtonHandle target, ComponentHandle scope) {
    if (auto access = mutationAccess(); !access) return access;
    OperationScope operation(this, true);
    Id scopeName;
    if (auto result = operation.beginValidated(target.id_, [&]() -> Result {
        auto targetId = layoutId(target);
        auto scopeId = layoutId(scope);
        if (!targetId || !find(*targetId) || (!std::holds_alternative<std::monostate>(scope) && (!scopeId || !find(*scopeId))) ||
            chord.key == Key::tab || chord.key == Key::escape || (chord.key == Key::other && !chord.letter))
            return rejectUsage("Ui::addShortcut", u"Provide a valid target, scope and key chord");
        if (auto r = configurationAccess(*targetId); !r) return r;
        if (chord.letter && !chord.ctrl) return rejectUsage("Ui::addShortcut", u"Letter shortcuts require Ctrl", *targetId);
        scopeName = scopeId.value_or(Id{});
        for (const auto& entry : shortcuts_)
            if (entry.scope == scopeName && entry.chord.key == chord.key && entry.chord.letter == chord.letter && entry.chord.ctrl == chord.ctrl && entry.chord.shift == chord.shift)
                return rejectUsage("Ui::addShortcut", u"Duplicate shortcut", *targetId);
        return {};
    }); !result) return result;
    shortcuts_.push_back({chord, target.id_, std::move(scopeName)});
    return {};
}
Result detail::UiState::keyDown(KeyPress key) {
    const auto revision = ++keyRevision_;
    OperationScope operation(this, true);
    if (auto access = beginHostInput(operation); !access) return access;
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    // A key that uses the keyboard shows the focus indicator. A modifier on its own does not (code review 2026-11-12,
    // item 2): Ctrl chords, a lone Alt, and the F10 that only closes an open menu all leave the state alone.
    const bool modifierOnly = key.ctrl || key.key == Key::alt || (key.key == Key::f10 && menu_);
    if (!modifierOnly && !keyboardCues_) { keyboardCues_ = true; focusCuesChanged(); }
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (revision != keyRevision_) return {};
    if (!composing_.empty()) return {Status::busy, u"Composition in progress"};
    if (menu_) return menuKeyDown(key);  // an open context menu owns the keyboard
    if (key.key == Key::escape && !key.repeat) {
        for (auto& [id, tip] : tooltips_) {
            if (tip.visible) {
                tip.visible = false; tip.dismissed = true;
                if (invalidate_) invalidate_();
                return {};
            }
        }
    }
    if (key.key == Key::escape && !popupSource_.empty()) { if (!key.repeat) closePopup(); return {}; }
    if (modal_ && !activeDialog_.empty() && key.key == Key::escape) {
        if (key.repeat) return {};
        return settleDialog(activeDialog_, false);
    }
    if (key.key == Key::tab) {
        auto order = focusOrder();
        if (order.empty()) return {Status::notFound, u"No component can receive focus"};
        auto it = std::find(order.begin(), order.end(), focus_);
        auto n = static_cast<long>(order.size());
        long index = it == order.end() ? (key.shift ? 0 : -1) : static_cast<long>(it - order.begin());
        index = (index + (key.shift ? -1 : 1) + n) % n;
        return moveFocus(order[static_cast<std::size_t>(index)]);
    }
    if ((key.key == Key::menu || (key.key == Key::f10 && key.shift)) && !key.ctrl) {
        if (key.repeat || focus_.empty()) return {};
        return openMenu(focus_, std::nullopt, std::nullopt);
    }
    auto* component = find(focus_);
    if (component) {
        if (auto result = available(focus_); !result) return result;
        if (auto it = textScrolls_.find(focus_); it != textScrolls_.end() && it->second.maximum > 0 && !key.ctrl && !key.shift) {
            auto& scroll = it->second;
            int next = scroll.state->offset;
            bool handled = true;
            // Sideways text: the offset counts from the start (right edge), so Left reads on, Right reads back.
            if (scroll.horizontal && key.key == Key::left) next += scroll.lineHeight;
            else if (scroll.horizontal && key.key == Key::right) next -= scroll.lineHeight;
            else if (scroll.horizontal && (key.key == Key::up || key.key == Key::down)) handled = false;
            else if (key.key == Key::up) next -= scroll.lineHeight;
            else if (key.key == Key::down) next += scroll.lineHeight;
            else if (key.key == Key::home) next = 0;
            else if (key.key == Key::end) next = scroll.maximum;
            else handled = false;
            if (handled) {
                scroll.state->offset = std::clamp(next, 0, scroll.maximum);
                scrolled();
                return {};
            }
        }
        const auto& type = componentType(component->kind);
        if (type.handlesKey(ComponentRead(*this, *component), key)) {
            ComponentWrite write(*this, *component);
            return type.keyDown(write, key);
        }
    }
    for (int scoped = 1; scoped >= 0; --scoped) for (const auto& entry : shortcuts_) {
        if ((scoped ? entry.scope == focus_ && !entry.scope.empty() : entry.scope.empty()) && entry.chord.key == key.key && entry.chord.letter == key.letter && entry.chord.ctrl == key.ctrl && entry.chord.shift == key.shift) {
            if (key.repeat) return {};
            if (modal_) {
                const auto* target = find(entry.target);
                if (target && target->page != "dialog") return {Status::blockedByModal, u"Dialog is open"};
            }
            return invoke(entry.target);
        }
    }
    return {};
}
namespace {
// Code-point stepping is the S1 support boundary: no grapheme clusters, no RTL.
unsigned step(std::u16string_view text, unsigned pos, int direction) {
    auto low = [&](unsigned i) { return i < text.size() && text[i] >= 0xdc00 && text[i] <= 0xdfff; };
    auto high = [&](unsigned i) { return i < text.size() && text[i] >= 0xd800 && text[i] <= 0xdbff; };
    if (direction < 0) {
        if (pos == 0) return 0;
        --pos;
        return pos && low(pos) && high(pos - 1) ? pos - 1 : pos;
    }
    if (pos >= text.size()) return static_cast<unsigned>(text.size());
    return high(pos) && low(pos + 1) ? pos + 2 : pos + 1;
}
}
Result detail::UiState::editKey(KeyPress key) {
    OperationScope operation(this);
    const Id target = focus_;
    const auto* component = find(target);
    if (!component) throw std::logic_error("Component has no field state");
    const auto identity = identityOf(*component);
    bool composing = false;
    if (auto access = inspectTextField(target, "editKey: composition", [&](const TextFieldState& editor) -> Result {
            composing = editor.editing().composing;
            return {};
        }); !access) return access;
    if (composing) return {Status::busy, u"The input method handles keystrokes during composition"};
    const bool multi = component->multiline;
    const unsigned visibleLines = component->visibleLines;
    ComponentWrite write(*this, *component);
    const auto selectLocal = [&](auto&& selection) {
        return write.updateInstance("editKey: selection", [&](ComponentWrite::Instance& instance) -> Result {
            auto& editor = *TextFieldState::from(instance);
            const auto& session = editor.editing();
            const auto [anchor, caret] = selection(editor, session);
            editor.select(anchor, caret);
            return {};
        });
    };
    const auto move = [&](auto&& position) {
        return selectLocal([&](const TextFieldState& editor, const EditSession& session) {
            const unsigned caret = position(editor, session);
            return Selection{key.shift ? session.selection.anchor : caret, caret};
        });
    };
    const auto edge = [&](const TextFieldState&, const EditSession& session) {
        return key.key == Key::home ? 0u : static_cast<unsigned>(session.text.size());
    };
    const auto expand = [&](auto&& position, bool& selected) {
        return write.updateInstance("editKey: expand selection", [&](ComponentWrite::Instance& instance) -> Result {
            auto& editor = *TextFieldState::from(instance);
            const auto& session = editor.editing();
            if (session.begin() == session.end()) editor.select(session.selection.caret, position(editor, session));
            selected = session.begin() != session.end();
            return {};
        });
    };
    if (multi && key.ctrl && !key.letter && (key.key == Key::home || key.key == Key::end)) return move(edge);
    // Ctrl+arrows and Ctrl+Backspace/Delete go by words: the stops a double click's words define (#83).
    if (key.ctrl && !key.letter && (key.key == Key::left || key.key == Key::right || key.key == Key::backspace || key.key == Key::del)) {
        const bool forward = key.key == Key::right || key.key == Key::del;
        const auto word = [&](const TextFieldState& editor, const EditSession& session) {
            return editor.wordStop(session.selection.caret, forward, dictionary());
        };
        if (key.key == Key::left || key.key == Key::right) return move(word);
        if (auto result = writable(target); !result) return result;
        bool selected = false;
        if (auto access = expand(word, selected); !access) return access;
        return selected ? replaceSelection(identity, u"") : Result{};
    }
    if (key.ctrl) {
        if (key.letter == u'Z') return travel(target, key.shift);
        if (key.letter == u'Y') return travel(target, true);
        if (key.letter == u'A') return selectLocal([](const TextFieldState&, const EditSession& session) {
            return Selection{0, static_cast<unsigned>(session.text.size())};
        });
        if (key.letter == u'C') return copy(target);
        if (key.letter == u'X') return cut(target);
        if (isRich(target) && (key.letter == u'B' || key.letter == u'I' || key.letter == u'U'))
            return toggleStyle(target, key.letter == u'B' ? StyleAttribute::bold : key.letter == u'I' ? StyleAttribute::italic : StyleAttribute::underline);
        if (key.letter == u'V') return pasteClipboard(target);
        return {};
    }
    switch (key.key) {
    case Key::left:
    case Key::right: {
        int direction = key.key == Key::left ? -1 : 1;
        return move([&](const TextFieldState&, const EditSession& session) {
            if (!key.shift && session.begin() != session.end()) return direction < 0 ? session.begin() : session.end();
            return step(session.text, session.selection.caret, direction);
        });
    }
    case Key::home: return multi ? moveLineEdge(target, false, key.shift) : move(edge);
    case Key::end: return multi ? moveLineEdge(target, true, key.shift) : move(edge);
    case Key::up: case Key::down:
        return multi ? moveLines(target, key.key == Key::up ? -1 : 1, 1, key.shift) : Result{};
    case Key::pageUp: case Key::pageDown:
        return multi ? moveLines(target, key.key == Key::pageUp ? -1 : 1, visibleLines, key.shift) : Result{};
    case Key::enter: {
        if (!multi) return {};
        if (auto result = writable(target); !result) return result;
        return replaceSelection(identity, u"\n");
    }
    case Key::backspace:
    case Key::del: {
        if (auto result = writable(target); !result) return result;
        bool selected = false;
        if (auto access = expand([&](const TextFieldState&, const EditSession& session) {
                return step(session.text, session.selection.caret, key.key == Key::del ? 1 : -1);
            }, selected); !access) return access;
        return deleteSelection(target);  // the Delete menu item runs the same path
    }
    default: return {};
    }
}
// The lines cursor keys move over: the last arrange's when they still describe the text, else a fresh
// arrange from the host, else the hard lines alone (no wrapping, one pixel per column).
Result detail::UiState::moveCursor(
    const Id& id, const std::function<bool(TextFieldState&, const TextFieldView&)>& move) {
    const Id target(id);
    OperationScope operation(this);
    if (auto access = available(target); !access) return access;
    const auto identity = identityOf(*find(target));
    TextIntent intent{identity};
    bool needsLayout = false;
    if (auto access = inspectOriginalInstance(identity, "moveCursor: capture", [&](const ComponentRead::Instance& instance, bool) -> Result {
            const auto& field = *TextFieldState::from(instance);
            captureTextIntent(intent, field);
            needsLayout = !field.hasCurrentLines(layoutRevision_);
            return {};
        }); !access) return access;
    if (auto relayout = relayout_; relayout && needsLayout) (*relayout)();
    if (auto access = continueTextIntent(intent, false); !access) return access;
    bool repaint = false;
    const auto* component = find(target);
    const unsigned visibleLines = component->visibleLines;
    ComponentWrite write(*this, *component);
    auto result = write.updateInstance("moveCursor: apply", [&](ComponentWrite::Instance& instance) -> Result {
        auto& field = *TextFieldState::from(instance);
        repaint = move(field, field.verticalView(layoutRevision_, visibleLines));
        return {};
    });
    if (repaint && invalidate_) invalidate_();
    return result;
}
Result detail::UiState::moveLineEdge(const Id& id, bool end, bool shift) {
    return moveCursor(id, [=](TextFieldState& field, const TextFieldView& view) {
        field.moveLineEdge(view, end, shift);
        return false;
    });
}
Result detail::UiState::moveLines(const Id& id, int direction, unsigned count, bool shift) {
    return moveCursor(id, [=](TextFieldState& field, const TextFieldView& view) {
        return field.moveLines(view, direction, count, shift);
    });
}
Result detail::UiState::keyUp(Key key) {
    const auto revision = ++keyRevision_;
    OperationScope operation(this);
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (revision != keyRevision_) return {};
    if (key != Key::space || keyArmed_.empty() || keyArmed_ != focus_) return {};
    auto target = std::exchange(keyArmed_, {});
    return invoke(target);
}
Result detail::UiState::pointerDown(std::string_view id, std::optional<std::size_t> option) {
    const Id target(id);
    const auto revision = ++pointerRevision_;
    const auto itemAt = [&]() -> std::optional<OptionValue> {
        const auto* component = find(target);
        if (!option || !component) return std::nullopt;
        auto row = componentType(component->kind).menuRow(ComponentRead(*this, *component), *option);
        return row && row->get() ? std::optional<OptionValue>(*row->get()) : std::nullopt;
    };
    const auto item = itemAt();
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(target); !access) return access;
    pointerPressed();
    if (auto result = available(target); !result) return result;
    const auto identity = identityOf(*find(target));
    const auto admitted = [&]() -> Result {
        if (auto access = componentAdmission(target, &identity.lifetime_); !access) return access;
        return focusable(*find(target));
    };
    if (auto result = admitted(); !result) return result;
    if (revision != pointerRevision_) return {};
    if (!popupSource_.empty() && popupSource_ != target) {
        closePopup();
        if (auto result = admitted(); !result) return result;
        if (revision != pointerRevision_) return {};
    }
    {
        const auto& component = *find(target);
        if (componentType(component.kind).ignoresPress(ComponentRead(*this, component), option)) return {};
    }
    endSliderDrag(false);
    if (auto result = moveFocus(target); !result) return result;
    // Focus notifications can remove, disable, hide, or add components. Revalidate and
    // reacquire the target before dispatch instead of retaining a vector pointer.
    refreshTooltips();
    if (auto result = admitted(); !result) return result;
    if (revision != pointerRevision_ || itemAt() != item) return {};
    auto& component = *find(target);
    ComponentWrite write(*this, component);
    componentType(component.kind).pointerDown(write, option);
    return {};
}
Result detail::UiState::pointerUp(std::string_view id, std::optional<std::size_t> option) {
    const Id target(id);
    const auto revision = ++pointerRevision_;
    OperationScope operation(this, true);
    if (auto access = operation.beginForComponent(target); !access) return access;
    if (auto result = available(target); !result) return result;
    if (revision != pointerRevision_) return {};
    auto armed = std::exchange(pointerArmed_, {}); endSliderDrag(true);
    auto pressedOption = std::exchange(pointerOption_, std::nullopt);
    auto pressedValue = std::exchange(pointerOptionValue_, std::nullopt);
    if (armed.empty() || armed != target) return {};
    auto* component = find(armed);
    ComponentWrite write(*this, *component);
    return componentType(component->kind).pointerUp(write, {armed, pressedOption, option, pressedValue});
}
void detail::UiState::cancelInput() {
    OperationScope operation(this);
    pendingClipboard_.reset();
    ++textSession_;
    ++keyRevision_;
    keyArmed_.clear();
    cancelPointer();
}
void detail::UiState::cancelPointer() {
    const auto revision = ++pointerRevision_;
    OperationScope operation(this);
    if (revision != pointerRevision_) return;
    endTextDrag();
    pointerArmed_.clear();
    pointerOption_.reset();
    pointerOptionValue_.reset();
    endSliderDrag(false);
    if (menu_) menu_->pressed.clear();
}
Result detail::UiState::setError(std::string_view id, std::u16string message) {
    OperationScope operation(this);
    const auto* component = find(id);
    // A write-back or a confirmation may finish after application code removed the field: nothing more is written to it.
    if (!component || removalPending(id)) return {Status::notFound, std::u16string(componentGone)};
    if (!componentType(component->kind).acceptsError()) return {Status::notSupported, u"Labels cannot have errors"};
    if (message.empty()) { if (auto it = errors_.find(id); it != errors_.end()) errors_.erase(it); }
    else errors_.insert_or_assign(component->id, std::move(message));
    return {};
}
void detail::UiState::enable(std::string_view id, bool enabled) {
    const Id target(id);
    OperationScope operation(this, true);
    if (!operation.beginForComponent(target) || !componentAdmission(target)) return;
    const auto identity = identityOf(*find(target));
    find(target)->enabled = enabled;
    const auto disabling = [&] {
        return !enabled && componentAdmission(target, &identity.lifetime_) && !find(target)->enabled;
    };
    if (disabling() && pendingClipboard_ && pendingClipboard_->target == target) pendingClipboard_.reset();
    if (disabling() && menu_ && menu_->target == target) closeMenu();
    if (disabling() && popupSource_ == target) closePopup();
    if (disabling() && focus_ == target) moveFocus({});
    refreshTooltips();
}
void detail::UiState::setReadOnly(std::string_view id, bool readOnly) {
    OperationScope operation(this);
    if (auto* component = find(id)) {
        if (readOnly && pendingClipboard_ && pendingClipboard_->target == id) pendingClipboard_.reset();
        component->readOnly = readOnly;
    }
}
void detail::UiState::check(std::string_view id, bool checked) {
    OperationScope operation(this);
    if (auto* component = find(id)) component->checked = checked;
}
Ui::Ui() : state_(std::make_unique<detail::UiState>(std::vector<detail::Component>{})), semantics_(new SemanticTree(*state_)) {}

Query<std::unique_ptr<Ui>> Ui::create() noexcept {
    return detail::publicOperation(nullptr, [] {
        return Query<std::unique_ptr<Ui>>{Status::ok, {}, std::unique_ptr<Ui>(new Ui)};
    });
}
SemanticTree& Ui::semantics() { return *semantics_; }
Ui::~Ui() = default;
std::string_view detail::creationTypeName(ComponentKind kind) {
    const auto* registered = findComponentType(kind);
    return registered ? registered->name() : "custom";
}
Result detail::UiState::validateCreationId(std::string_view id, bool ownReservation) const {
    if (id.empty()) return {Status::invalidValue, u"id must not be empty"};
    const auto* existing = find(id);
    auto overlay = overlayIds.find(id);
    // The innermost reservation is the creation's own when it checks again, so it is not another creation's.
    const auto others = creating_.end() - (ownReservation && !creating_.empty() ? 1 : 0);
    const auto reserved = std::find_if(creating_.begin(), others, [&](const auto& entry) { return entry.first == id; });
    if (!existing && overlay == overlayIds.end() && reserved == others) return {};
    const auto type = existing ? creationTypeName(existing->kind)
                               : reserved != others ? reserved->second : std::string_view(overlay->second);
    // Component IDs are opaque bytes. Escape nonprinting bytes for the diagnostic.
    std::u16string displayId;
    constexpr std::u16string_view hex = u"0123456789abcdef";
    for (unsigned char byte : id) {
        if (byte >= 0x20 && byte <= 0x7e && byte != '\\' && byte != '\'') {
            displayId.push_back(byte);
        } else {
            displayId += u"\\x";
            displayId.push_back(hex[byte >> 4]);
            displayId.push_back(hex[byte & 0x0f]);
        }
    }
    return {Status::invalidValue, u"id '" + displayId + u"' is already in use; existing component type: " + utf16FromUtf8(type)};
}
Result detail::UiState::rejectUsage(std::string_view operation, std::u16string message, std::string_view component,
                                   bool writeDebugOutput) {
    RenderDiagnostic event;
    event.severity = DiagnosticSeverity::error;
    event.kind = DiagnosticKind::usageError;
    event.code = "usageError";
    event.operationId = operation;
    event.componentId = component;
    event.nativeMessage = utf8FromUtf16(message);
    auto diagnostic = "Isoduo usageError " + event.operationId + ": " + event.nativeMessage;
    diagnosticMessages.push_back(diagnostic);
    if (writeDebugOutput) outputDiagnostic(diagnostic + "\n");
    if (auto receiver = usageDiagnostic_.hold(); receiver && !stopped()) {
        // Application diagnostics can mutate the UI. Drawing keeps the area and its commands borrowed.
        if (drawing_) drawingUsageDiagnostics_.push_back(std::move(event));
        else (*receiver)(std::move(event));
    }
    return {Status::invalidValue, std::move(message)};
}
void detail::UiState::deliverDrawingUsageDiagnostics() {
    auto pending = std::exchange(drawingUsageDiagnostics_, {});
    for (auto& event : pending) {
        auto receiver = usageDiagnostic_.hold();
        if (stopped() || !receiver) break;
        (*receiver)(std::move(event));
    }
}
void detail::UiState::onUsageDiagnostic(std::function<void(RenderDiagnostic)> callback) {
    usageDiagnostic_ = std::move(callback);
}
Result detail::UiState::mutationAccess() const {
    if (std::this_thread::get_id() != owner_) return {Status::wrongThread, u"Operation requires the UI thread"};
    if (drawing_) return {Status::busy, u"Drawing in progress"};
    return {};
}
Result detail::UiState::creationAccess() const {
    if (auto access = mutationAccess(); !access) return access;
    if (stopped()) return {Status::failed, u"UI is stopped"};
    if (rendererFailed_) return {Status::rendererFailed, u"Renderer failed"};
    return {};
}
const std::vector<std::string>& Ui::diagnostics() const { return state_->diagnosticMessages; }
const std::shared_ptr<const StopReason>& Ui::stopReason() const noexcept { return state_->stopReason(); }
Result detail::admitCreation(UiState& state, const Component& component, std::string_view operation, Result extra,
                             bool recheck) {
    if (auto access = state.creationAccess(); !access) return access;
    auto reject = [&](std::u16string message) { return state.rejectUsage(operation, std::move(message), component.id); };
    if (auto id = state.validateCreationId(component.id, recheck); !id) return reject(std::move(id.message));
    if (!validTextFlow(component)) return reject(u"config has invalid text alignment, justification, or spacing");
    if (auto support = UiState::writingSupport(component); !support) return reject(std::move(support.message));
    if (!extra) return reject(std::move(extra.message));
    return {};
}
template <class Handle>
static Query<Handle> rejectCreation(detail::UiState& state, std::string_view operation, std::string_view id, std::u16string message) {
    auto failure = state.rejectUsage(operation, std::move(message), id);
    return {failure.status, std::move(failure.message), std::nullopt};
}
// Every component creation: one component of `kind`, the same checks in the same order, then `create` (the matching
// UiState::add_x). `extra` is a check of the type's own parameters, made after the shared ones.
template <class Handle, class Create>
static Query<Handle> addComponent(detail::UiState& state, ComponentKind kind, ComponentConfig config, Create create,
                                  Result extra = {}, std::source_location site = std::source_location::current()) {
    detail::Component component(kind, std::move(config));
    if (auto admitted = detail::admitCreation(state, component, site.function_name(), std::move(extra)); !admitted)
        return {admitted.status, std::move(admitted.message), std::nullopt};
    const auto id = component.id;
    try { return {Status::ok, {}, create(std::move(component))}; }
    catch (const std::invalid_argument& error) {
        return rejectCreation<Handle>(state, site.function_name(), id, detail::utf16FromUtf8(error.what()));
    }
}
Query<TooltipHandle> Ui::addTooltip(std::string id, ComponentHandle source, std::u16string text, unsigned delayMs) {
    return detail::publicOperation(state_.get(), [&]() -> Query<TooltipHandle> {
        Id sourceId;
        std::optional<TooltipHandle> handle;
        const auto created = state_->createValidated(id, "tooltip", [&](bool recheck) -> Result {
            if (auto access = state_->creationAccess(); !access) return access;
            if (auto valid = state_->validateCreationId(id, recheck); !valid)
                return state_->rejectUsage("Ui::addTooltip", std::move(valid.message), id);
            if (auto planned = state_->planTooltip(source, text, sourceId); !planned)
                return state_->rejectUsage("Ui::addTooltip", std::move(planned.message), id);
            return {};
        }, [&] {
            handle = state_->addTooltip(source, std::move(text), delayMs, sourceId);
            state_->tooltipIds.emplace(sourceId, id);
            state_->overlayIds.emplace(id, "tooltip");
        });
        if (!created) return {created.status, created.message, std::nullopt};
        return {Status::ok, {}, std::move(*handle)};
    });
}
Query<DialogHandle> Ui::addDialog(std::string id, std::vector<ComponentHandle> members, ComponentHandle initial, ButtonHandle fallback, std::function<void(bool)> result, std::optional<LabelHandle> name) {
    return detail::publicOperation(state_.get(), [&]() -> Query<DialogHandle> {
        detail::UiState::DialogPlan plan;
        std::optional<DialogHandle> handle;
        const auto created = state_->createValidated(id, "dialog", [&](bool recheck) -> Result {
            if (auto access = state_->creationAccess(); !access) return access;
            if (auto valid = state_->validateCreationId(id, recheck); !valid)
                return state_->rejectUsage("Ui::addDialog", std::move(valid.message), id);
            if (auto planned = state_->planDialog(members, initial, fallback, result, name, plan); !planned)
                return state_->rejectUsage("Ui::addDialog", std::move(planned.message), id);
            return {};
        }, [&] {
            handle = state_->addDialog(id, std::move(plan), std::move(result));
            state_->overlayIds.emplace(id, "dialog");
        });
        if (!created) return {created.status, created.message, std::nullopt};
        return {Status::ok, {}, std::move(*handle)};
    });
}
Result Ui::addShortcut(Shortcut chord, ButtonHandle target, ComponentHandle scope) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->addShortcut(chord, std::move(target), std::move(scope));
    });
}
Result Ui::connectConfirmation(ButtonHandle button, std::vector<ConfirmField> fields,
        std::function<ConfirmationResult(const std::vector<ConfirmFieldChange>&)> submit) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->connectConfirmation(std::move(button), std::move(fields), std::move(submit));
    });
}
Result Ui::onChange(std::function<void()> callback) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        if (auto access = state_->mutationAccess(); !access) return access;
        state_->onChange(std::move(callback));
        return {};
    });
}
MotionPreference Ui::motionPreference() const { return state_->motionPreference(); }
Result Ui::onMotionPreferenceChange(std::function<void(MotionPreference)> callback) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->onMotionPreferenceChange(std::move(callback));
    });
}
Result Ui::simulateFrame(std::chrono::steady_clock::duration advance) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->simulateFrame(advance);
    });
}
Result Ui::simulateSystemMotion(MotionPreference preference) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->simulateSystemMotion(preference);
    });
}
Result Ui::setPresentation(const PresentationSettings& settings) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->setPresentation(settings);
    });
}
Query<bool> Ui::animating() const {
    return detail::publicOperation(state_.get(), [&]() -> Query<bool> {
        return state_->animating();
    });
}
Query<std::optional<HoverTarget>> Ui::hover() const {
    return detail::publicOperation(state_.get(), [&]() -> Query<std::optional<HoverTarget>> {
        return state_->hoverQuery();
    });
}
Result Ui::simulateHover(const ComponentHandle& target, std::optional<OptionValue> item) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        auto id = state_->layoutId(target);
        if (!id) return {Status::notFound, u"Component no longer exists"};
        return state_->simulateHover(*id, item);
    });
}
Result Ui::clearSimulatedHover() {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->clearSimulatedHover();
    });
}
const PresentationSettings& Ui::presentation() const { return state_->presentation(); }
Result Ui::setPaletteOverrides(std::vector<PaletteOverride> overrides) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        return state_->setPaletteOverrides(std::move(overrides));
    });
}
const std::vector<PaletteOverride>& Ui::paletteOverrides() const { return state_->paletteOverrides(); }
Query<Palette> Ui::effectivePalette(const Appearance& appearance, const ThemeVariant& variant) const {
    return detail::publicOperation(state_.get(), [&]() -> Query<Palette> {
        return state_->queryPalette(appearance, variant);
    });
}
Result Ui::bindAppearance(const Appearance* appearance) {
    return detail::publicOperation(state_.get(), [&]() -> Result {
        if (auto access = state_->mutationAccess(); !access) return access;
        state_->bindAppearance(appearance);
        return {};
    });
}

bool Ui::focusIndicatorVisible() const { return state_->focusIndicatorVisible(); }
detail::UiState& detail::access(Ui& ui) { return *ui.state_; }
const detail::UiState& detail::access(const Ui& ui) { return *ui.state_; }

}

namespace isoduo {
void detail::UiState::semanticFrame(const Frame& frame) {
    OperationScope operation(this);
    semanticBounds_.clear(); semanticOptions_.clear(); semanticOrder_.clear(); semanticPositions_.clear();
    auto store = [&](const Placement& p) {
        if (retiredComponent(p.component)) return;
        auto rect = intersect(p.bounds, p.clip);
        // An open dropdown panel repeats its dropdown's id; only its option rectangles are kept.
        // Modal dialog members are popups too, but they are ordinary components with their own bounds.
        if (!p.dropdownPanel && rect.w > 0 && rect.h > 0) semanticBounds_[p.id] = rect;
        if (!p.dropdownPanel) { semanticOrder_.push_back(p.id); semanticPositions_[p.id] = p.bounds; }
        auto& options = semanticOptions_[p.id];
        if (p.dropdownPanel) {
            if (const auto popup = popupParts(p)) options.assign(popup->items, {});
            for (std::size_t i=0; i<p.options.size() && p.optionStart+i < options.size(); ++i) options[p.optionStart+i] = intersect(p.options[i], p.clip);
        } else for (auto option : p.options) options.push_back(intersect(option, p.clip));
        components_.readInOrder([&](const Component& component) {
            if (component.target != p.id || removalPending(component.id)) return;
            const std::vector<Line>* lines = nullptr;
            if (component.labelKind == LabelKind::name) lines = &p.labelLines;
            else if (component.labelKind == LabelKind::description) lines = &p.descriptionLines;
            else if (component.labelKind == LabelKind::error) lines = &p.errorLines;
            if (!lines) return;
            for (const auto& line : *lines) {
                auto r = intersect(line.bounds, p.clip);
                if (r.w <= 0 || r.h <= 0) continue;
                auto it = semanticBounds_.find(component.id);
                if (it == semanticBounds_.end()) semanticBounds_[component.id] = r;
                else {
                    auto old = it->second; int x = std::min(old.x, r.x), y = std::min(old.y, r.y);
                    it->second = {x, y, std::max(old.x + old.w, r.x + r.w) - x, std::max(old.y + old.h, r.y + r.h) - y};
                }
            }
        });
    };
    for (const auto& p : frame.items) store(p);
    for (const auto& p : frame.overlays) {
        if (retiredComponent(p.component)) continue;
        if (p.tooltip) {
            auto id = tooltipIds.find(p.id);
            if (id != tooltipIds.end()) { auto r = intersect(p.bounds, p.clip); if (r.w > 0 && r.h > 0) semanticBounds_[id->second] = r; }
        } else if (!p.menu) store(p);
    }
    menuFrame(frame);
    if (frame.modal && !activeDialog_.empty()) semanticBounds_[activeDialog_] = frame.modalPanel;
#ifndef NDEBUG
    for (const auto& id : semanticOrder_) {
        if (stopped()) break;
        if (removalPending(id)) continue;
        auto s = describe(id); auto c = find(id);  // describe() reads sources, which may move the record
        if (c && s && componentType(c->kind).needsName() && s->name.empty() && diagnosedNames_.insert(id).second)
        {
            auto message = id + " has no name";
            diagnosticMessages.push_back(message);
            outputDiagnostic(message);
        }
    }
#endif
}
std::string detail::UiState::semanticPage(std::string_view id) const {
    auto c = find(id); if (!c) return {};
    if (c->page == "dialog") return "modal";
    auto it = pageMembers_.find(id);
    if (it == pageMembers_.end()) return "shared";
    const auto borrow = borrowComponent("semanticPage");
    const auto* owner = components_.find(it->second.first);
    if (!owner) throw std::logic_error("Component has no pages");
    return PageModule::value(ComponentRead::Instance(owner->state.get()), it->second.second).id;
}
Query<NodeSnapshot> detail::UiState::semanticGet(const NodeRef& ref, std::optional<std::uint64_t> expected) {
    auto& u = *this;
    if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
    if (u.stopped()) return {Status::failed, {}, {}};
    if (expected) {
        const auto instance = u.semanticInstances_.find(ref.id);
        if (instance == u.semanticInstances_.end() || instance->second != *expected)
            return {Status::notFound, {}, {}};
    }
    if (auto menu = u.menuNode(ref)) return *menu;
    auto c = u.find(ref.id);
    if (!c) {
        auto overlay = u.overlayIds.find(ref.id);
        if (overlay == u.overlayIds.end() || ref.item) return {Status::notFound, {}, {}};
        NodeSnapshot n; n.ref = ref; n.role = overlay->second == "dialog" ? Role::dialog : Role::tooltip;
        auto [instance, inserted] = u.semanticInstances_.try_emplace(ref.id, 0);
        if (inserted) instance->second = ++u.nextSemanticInstance_;
        n.instance = instance->second;
        if (n.role == Role::dialog) {
            const auto label = u.dialogs_.at(ref.id).nameLabel;
            if (const auto* source = u.find(label); source && !u.removalPending(label)) {
                const auto identity = u.identityOf(*source);
                auto name = u.text(label);
                if (u.stopped()) return {Status::failed, {}, {}};
                if (u.sameInstance(identity) && !u.removalPending(label) && u.dialogs_.at(ref.id).nameLabel == label) {
                    n.name = std::move(name);
                    n.labelledBy.push_back({label});
                }
            }
            n.hidden = !u.modal_ || u.activeDialog_ != ref.id;
        }
        else for (const auto& [source, id] : u.tooltipIds) if (id == ref.id) {
            auto tip = u.tooltips_.find(source);
            if (tip != u.tooltips_.end()) { n.name = tip->second.text; n.hidden = !tip->second.visible; }
        }
        auto bounds = u.semanticBounds_.find(ref.id);
        if (!n.hidden && bounds != u.semanticBounds_.end()) { n.bounds = bounds->second; n.visible = true; }
        if (n.role == Role::dialog && !n.hidden && !u.rendererFailed_) n.verbs.push_back(Verb::cancel);
        return {Status::ok, {}, n};
    }
    const auto identity = u.identityOf(*c);
    const auto description = u.describe(ref.id, true);
    if (u.stopped()) return {Status::failed, {}, {}};
    if (!description) return {Status::notFound, {}, {}};
    return u.semanticNode(ref, identity, *description);
}
Query<NodeSnapshot> detail::UiState::semanticNode(const NodeRef& ref, const ComponentIdentity& identity,
                                                  const ComponentSnapshot& s) {
    auto& u = *this;
    if (stopped()) return {Status::failed, {}, {}};
    if (!sameInstance(identity) || removalPending(identity.id_)) return {Status::notFound, {}, {}};
    const auto* c = find(identity.id_);
    NodeSnapshot n;
    n.ref = ref; n.role = detail::componentType(c->kind).role();
    auto [instance, inserted] = u.semanticInstances_.try_emplace(ref.id, 0);
    if (inserted) instance->second = ++u.nextSemanticInstance_;
    n.instance = instance->second;
    n.hidden = u.available(ref.id, true).status == Status::hidden;
    n.blockedByModal = u.modal_ && c->page != "dialog";
    if (!ref.item) {
        // Component nodes copy the owning common part; options start from defaults below.
        static_cast<CommonState&>(n) = static_cast<const CommonState&>(s);
        if (!n.hidden) { auto bounds = u.semanticBounds_.find(ref.id); if (bounds != u.semanticBounds_.end()) n.bounds = bounds->second; }
        for (const auto& id : s.labels) { auto label = u.find(id); if (label && label->labelKind == LabelKind::name) n.labelledBy.push_back({id}); else if (label && (label->labelKind == LabelKind::description || label->labelKind == LabelKind::error)) n.describedBy.push_back({id}); }
        detail::componentType(c->kind).describeNode(detail::ComponentRead(u, *c), s, ref, n);
    } else {
        auto it = std::find_if(s.items.begin(), s.items.end(), [&](const auto& o) { return o.value == *ref.item; });
        if (it == s.items.end()) return {Status::notFound, {}, {}};
        if (auto itemRole = detail::componentType(c->kind).itemRole()) n.role = *itemRole;
        else return {Status::notFound, {}, {}};
        n.name = it->label; n.selected = it->selected; n.enabled = it->enabled; n.invalid = it->invalid;
        n.focusable = s.focusable && it->enabled && (!detail::componentType(c->kind).opensPopup() || s.expanded);
        n.focused = n.focusable && s.focused && detail::focusOption(s) == ref.item;
        n.bounds.reset(); auto pos = static_cast<size_t>(it - s.items.begin()); auto rects = u.semanticOptions_.find(ref.id);
        if (!n.hidden && (!detail::componentType(c->kind).opensPopup() || s.expanded) && rects != u.semanticOptions_.end() && pos < rects->second.size()) { auto r = rects->second[pos]; if (r.w > 0 && r.h > 0) n.bounds = r; }
        n.visible = n.bounds.has_value();
        n.verbs = it->enabled ? u.snapshotVerbs(*c, s, true) : std::vector<Verb>{};
    }
    return {Status::ok, {}, n};
}
NodeRef detail::UiState::semanticParent(const NodeRef& ref) const {
    if (ref.id.empty()) return {};
    if (ref.item) return NodeRef{ref.id};
    if (auto owner = detail::menuOwnerId(ref.id)) return NodeRef{std::string(*owner)};
    if (auto dialog = dialogFor(ref.id)) return NodeRef{std::string(*dialog)};
    return {};
}
Query<std::vector<NodeRef>> detail::UiState::semanticChildren(const NodeRef& parent) {
    auto& u = *this;
    if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
    if (u.stopped()) return {Status::failed, {}, {}};
    if (auto menu = u.menuChildren(parent)) return {Status::ok, {}, std::move(*menu)};
    if (parent.id.empty() && !parent.item) return {Status::ok, {}, semanticChildRefs(parent, nullptr, nullptr)};
    if (const auto* component = find(parent.id)) {
        const auto identity = identityOf(*component);
        const auto description = describe(parent.id, true);
        if (stopped()) return {Status::failed, {}, {}};
        if (!description) return {Status::notFound, {}, {}};
        auto node = semanticNode(parent, identity, *description);
        if (!node) return {node.status, std::move(node.message), {}};
        return {Status::ok, {}, semanticChildRefs(parent, node.get(), &*description)};
    }
    auto node = semanticGet(parent);
    if (!node) return {node.status, std::move(node.message), {}};
    return {Status::ok, {}, semanticChildRefs(parent, node.get(), nullptr)};
}
std::vector<NodeRef> detail::UiState::semanticChildRefs(const NodeRef& parent, const NodeSnapshot* node,
                                                        const ComponentSnapshot* owner) {
    auto& u = *this;
    std::vector<NodeRef> result;
    if (parent.id.empty() && !parent.item) {
        u.components_.readInOrder([&](const Component& c) {
            if (c.page != "dialog" && !u.removalPending(c.id)) result.push_back({c.id});
        });
        for (const auto& [id, type] : u.overlayIds) result.push_back({id});
        std::stable_sort(result.begin(), result.end(), [&](const NodeRef& a, const NodeRef& b) {
            auto ai = u.semanticPositions_.find(a.id), bi = u.semanticPositions_.find(b.id);
            if (ai == u.semanticPositions_.end()) return false;
            if (bi == u.semanticPositions_.end()) return true;
            return ai->second.y != bi->second.y ? ai->second.y < bi->second.y : ai->second.x < bi->second.x;
        });
    } else if (!parent.item && node->role == Role::dialog) {
        const auto& members = dialogs_.at(parent.id).members;
        components_.readInOrder([&](const Component& c) {
            if (std::find(members.begin(), members.end(), c.id) != members.end() && !removalPending(c.id))
                result.push_back({c.id});
        });
    } else if (!parent.item && owner) {
        for (const auto& option : owner->items) result.push_back({parent.id, option.value});
        if (menu_ && menu_->target == parent.id) result.push_back({detail::makeMenuNodeId(parent.id)});
    }
    return result;
}
Query<Palette> detail::UiState::semanticPalette() {
    auto& u = *this;
    if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
    if (u.stopped()) return {Status::failed, {}, {}};
    if (!u.boundAppearance()) return {Status::notFound, u"No appearance is bound to this Ui", {}};
    return {Status::ok, {}, u.effectivePalette(*u.boundAppearance())};
}
Query<Color> detail::UiState::semanticTextColor(const NodeRef& ref, std::string_view name) {
    auto& u = *this;
    if (std::this_thread::get_id() != u.owner_) return {Status::wrongThread, {}, {}};
    if (u.stopped()) return {Status::failed, {}, {}};
    if (ref.item || !u.find(ref.id) || u.removalPending(ref.id)) return {Status::notFound, {}, {}};
    if (!u.isRich(ref.id)) return {Status::notSupported, u"Not a rich text field", {}};
    if (auto named = u.namedColor(ref.id, name)) return {Status::ok, {}, *named};
    if (!u.boundAppearance()) return {Status::notFound, u"No appearance is bound to this Ui", {}};
    return {Status::ok, {}, u.effectivePalette(*u.boundAppearance()).text};
}
std::vector<NodeSnapshot> detail::UiState::semanticSnapshot() {
    std::vector<NodeSnapshot> nodes;
    enum class ChildKind { overlay, component, tooltip };
    struct ChildIdentity {
        ChildKind kind{ChildKind::overlay};
        std::optional<ComponentIdentity> identity;
    };
    auto visit = [&](auto&& self, std::vector<NodeRef> refs, const ComponentSnapshot* owner) -> void {
        // Resolve the sibling identities before the first sibling can run application code.
        std::vector<ChildIdentity> children;
        children.reserve(refs.size());
        for (const auto& ref : refs) {
            const auto* component = find(ref.id);
            auto& child = children.emplace_back();
            if (component) {
                child.kind = ChildKind::component;
                child.identity = identityOf(*component);
            } else if (const auto overlay = overlayIds.find(ref.id);
                     overlay != overlayIds.end() && overlay->second == "tooltip") {
                child.kind = ChildKind::tooltip;
                const auto tip = std::find_if(tooltipIds.begin(), tooltipIds.end(),
                    [&](const auto& entry) { return entry.second == ref.id; });
                if (tip != tooltipIds.end())
                    if (const auto* source = find(tip->first)) child.identity = identityOf(*source);
            }
        }
        for (std::size_t index = 0; index < refs.size(); ++index) {
            const auto& ref = refs[index];
            const auto& [kind, identity] = children[index];
            if (stopped()) return;
            if (kind == ChildKind::component) {
                if (!sameInstance(*identity) || removalPending(ref.id)) continue;
                if (ref.item && owner) {
                    auto node = semanticNode(ref, *identity, *owner);
                    if (node) nodes.push_back(std::move(*node.get()));
                    continue;
                }
                const auto description = describe(ref.id, true);
                if (!description) continue;
                auto node = semanticNode(ref, *identity, *description);
                if (!node) continue;
                auto descendants = semanticChildRefs(ref, node.get(), &*description);
                nodes.push_back(std::move(*node.get()));
                self(self, std::move(descendants), &*description);
            } else if (!find(ref.id)) {
                if (kind == ChildKind::tooltip && identity && !sameInstance(*identity)) continue;
                auto node = semanticGet(ref);
                if (!node) continue;
                auto descendants = menuChildren(ref);
                if (!descendants) descendants = semanticChildRefs(ref, node.get(), nullptr);
                nodes.push_back(std::move(*node.get()));
                self(self, std::move(*descendants), nullptr);
            }
        }
    };
    visit(visit, semanticChildRefs({}, nullptr, nullptr), nullptr);
    return nodes;
}
void detail::UiState::semanticDiff() {
    const bool wasEmpty = semanticPending_.empty();
    auto after = semanticSnapshot();
    if (stopped()) return;
    // A read during this capture may have removed a node already taken: what is gone is not in the snapshot.
    std::erase_if(after, [&](const NodeSnapshot& node) {
        if (removalPending(node.ref.id)) return true;
        if (node.role == Role::tooltip && !overlayIds.contains(node.ref.id)) return true;
        const auto instance = semanticInstances_.find(node.ref.id);
        return instance == semanticInstances_.end() || instance->second != node.instance;
    });
    std::vector<SemanticEvent> changes;
    auto emit = [&](SemanticEventKind kind, NodeRef ref, std::string property = {}, std::optional<bool> hidden = {},
                    std::optional<std::uint64_t> instance = {}) {
        auto same = [&](const SemanticEvent& e) { return e.kind == kind && e.ref == ref && e.property == property; };
        if (std::none_of(changes.begin(), changes.end(), same))
            changes.push_back({kind, std::move(ref), std::move(property), hidden, {}, instance});
    };
    auto find = [](const auto& nodes, const NodeRef& ref) -> const NodeSnapshot* {
        auto i = std::find_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.ref == ref; });
        return i == nodes.end() ? nullptr : &*i;
    };
    auto deepestFocus = [](const auto& nodes) -> const NodeSnapshot* {
        const NodeSnapshot* component = nullptr;
        for (const auto& node : nodes) if (node.focused) {
            if (node.ref.item) return &node;
            component = &node;
        }
        return component;
    };
    const auto previousFocus = deepestFocus(semanticBefore_);
    const auto nextFocus = deepestFocus(after);
    if (nextFocus && (!previousFocus || previousFocus->ref != nextFocus->ref || previousFocus->instance != nextFocus->instance))
        emit(SemanticEventKind::focusChanged, nextFocus->ref, {}, {}, nextFocus->instance);
    // A menu's structure changes belong to the component that owns it.
    auto ownerOf = [](const NodeRef& ref) -> NodeRef {
        if (auto target = detail::menuOwnerId(ref.id)) return NodeRef{std::string(*target)};
        return ref.item ? NodeRef{ref.id} : NodeRef{};
    };
    for (const auto& old : semanticBefore_) {
        const auto* current = find(after, old.ref);
        if (old.role == Role::menu && (!current || old.instance != current->instance)) {
            if (const auto* owner = find(semanticBefore_, ownerOf(old.ref)))
                closedMenuOwners_.emplace(old.instance, owner->instance);
            changes.push_back({.kind = SemanticEventKind::menuClosed, .ref = old.ref,
                               .property = {}, .hidden = {}, .instance = old.instance});
        }
        if (!current) emit(SemanticEventKind::structureChanged, ownerOf(old.ref));
    }
    for (const auto& node : after) if (!node.ref.item) {
        std::vector<NodeRef> beforeItems, afterItems;
        for (const auto& old : semanticBefore_) if (old.ref.item && old.ref.id == node.ref.id) beforeItems.push_back(old.ref);
        for (const auto& current : after) if (current.ref.item && current.ref.id == node.ref.id) afterItems.push_back(current.ref);
        if (beforeItems != afterItems) emit(SemanticEventKind::structureChanged, node.ref);
    }
    for (const auto& node : after) {
        auto old = find(semanticBefore_, node.ref);
        const bool added = !old || node.instance != old->instance;
        if (added && node.role == Role::menu)
            changes.push_back({.kind = SemanticEventKind::menuOpened, .ref = node.ref,
                               .property = {}, .hidden = {}, .instance = node.instance});
        if (added) {
            emit(SemanticEventKind::structureChanged, node.role == Role::menu ? ownerOf(node.ref) : node.ref.item ? NodeRef{node.ref.id} : NodeRef{});
            continue;
        }
        if (node.hidden != old->hidden) {
            if (node.role == Role::dialog || node.role == Role::tooltip)
                emit(SemanticEventKind::propertyChanged, node.ref, "hidden", node.hidden, node.instance);
            emit(SemanticEventKind::structureChanged, {});
        }
        auto property = [&](bool changed, const char* name) {
            if (changed) emit(SemanticEventKind::propertyChanged, node.ref, name, {}, node.instance);
        };
        property(node.name != old->name, "name"); property(node.value != old->value, "value");
        property(node.enabled != old->enabled, "enabled"); property(node.readOnly != old->readOnly, "readOnly");
        property(node.checked != old->checked, "checked"); property(node.selected != old->selected, "selected");
        property(node.expanded != old->expanded, "expanded"); property(node.invalid != old->invalid, "invalid");
        property(node.blockedByModal != old->blockedByModal, "blockedByModal");
        property(node.numericValue != old->numericValue, "numericValue");
        property(node.textAlign != old->textAlign, "textAlign"); property(node.justifyMethod != old->justifyMethod, "justifyMethod");
        property(node.lineSpacing != old->lineSpacing, "lineSpacing");
        property(node.paragraphSpacing != old->paragraphSpacing, "paragraphSpacing");
        property(node.styles != old->styles, "styles"); property(node.typingStyle != old->typingStyle, "typingStyle");
        property(node.wordSegmentation != old->wordSegmentation, "wordSegmentation");
        if (node.scroll && old->scroll) {
            property(node.scroll->firstLine != old->scroll->firstLine, "scrollLine");
            property(node.scroll->visibleLines != old->scroll->visibleLines, "visibleLines");
        }
        property(node.writingMode != old->writingMode, "writingMode"); property(node.verticalDigits != old->verticalDigits, "verticalDigits");
        if (node.role == Role::textField && node.value != old->value)
            changes.push_back({.kind = SemanticEventKind::textChanged, .ref = node.ref,
                               .property = {}, .hidden = {}, .textChange = SemanticTextChange{old->value, node.value},
                               .instance = node.instance});
        if (node.textSelection && old->textSelection && (node.textSelection->anchor != old->textSelection->anchor || node.textSelection->caret != old->textSelection->caret))
            emit(SemanticEventKind::textSelectionChanged, node.ref, {}, {}, node.instance);
        if (node.bounds != old->bounds) emit(SemanticEventKind::layoutChanged, {});
    }
    semanticBefore_.clear();
    semanticPending_.insert(semanticPending_.end(), std::make_move_iterator(changes.begin()), std::make_move_iterator(changes.end()));
    if (wasEmpty && !semanticPending_.empty() && semanticSchedule_) semanticSchedule_();
}
Query<Subscription> detail::UiState::subscribeSemantics(std::function<void(const SemanticEvent&)> callback) {
    if (auto access = mutationAccess(); !access)
        return {access.status, std::move(access.message), {}};
    if (!callback) {
        auto rejected = rejectUsage("SemanticTree::subscribe", u"A subscriber callback is required");
        return {rejected.status, std::move(rejected.message), {}};
    }
    const auto id = nextSemanticSubscriber_ + 1;
    std::weak_ptr<void> lifetime = lifetime_;
    auto* state = this;
    auto entry = std::make_shared<std::function<void(const SemanticEvent&)>>(std::move(callback));
    auto subscription = Subscription([state, lifetime, id] {
        if (!lifetime.expired()) state->semanticSubscribers_.erase(id);
    });
    semanticSubscribers_.emplace(id, std::move(entry));
    nextSemanticSubscriber_ = id;
    return {Status::ok, {}, std::move(subscription)};
}
void detail::UiState::dispatchSemanticEvents() {
    auto& u = *this;
    if (std::this_thread::get_id() != u.owner_ || u.stopped() || u.drawing_ || u.semanticDispatching_) return;
    u.semanticDispatching_ = true;
    struct Reset { bool& dispatching; ~Reset() { dispatching = false; } } reset{u.semanticDispatching_};
    for (unsigned round = 0; round < 64 && !u.semanticPending_.empty(); ++round) {
        auto batch = std::exchange(u.semanticPending_, {});
        for (const auto& event : batch) {
            // Keep callbacks alive through unsubscription without copying their state.
            auto subscribers = u.semanticSubscribers_;
            for (const auto& [id, callback] : subscribers) if (u.semanticSubscribers_.contains(id)) {
                u.callApplication(detail::Stop{"SemanticTree::dispatchEvents: subscriber"}, std::array<bool*, 0>{},
                                  [&] { (*callback)(event); });
                if (u.stopped()) return;
            }
            if (event.kind == SemanticEventKind::menuClosed && event.instance)
                u.closedMenuOwners_.erase(*event.instance);
        }
        u.commitRemovals();
        if (u.stopped()) return;
    }
    u.semanticDispatching_ = false;
    if (!u.semanticPending_.empty() && u.semanticSchedule_) u.semanticSchedule_();
}
}
