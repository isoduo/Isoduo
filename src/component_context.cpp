// The members of the component context (component_context.hpp) that reach into UiState. Everything here is the shared UI
// foundation speaking for a component; a module sees only the declarations.
#include "component_context.hpp"
#include "component_type.hpp"
#include "components/text_field_state.hpp"
#include "core_internal.hpp"
#include <algorithm>
#include <stdexcept>

namespace isoduo::detail {
std::optional<ComponentRead> readOf(UiState& ui, std::string_view id) {
    if (const auto* component = ui.find(id)) return ComponentRead(ui, *component);
    return std::nullopt;
}
Component& ComponentRead::record() const {
    if (auto* current = ui_.find(id_)) return *current;
    if (!removed_) {
        ComponentConfig config;
        config.id = id_;
        config.enabled = false;
        config.readOnly = true;
        removed_ = std::make_shared<Component>(kind_, std::move(config));
    }
    return *removed_;
}
std::optional<ComponentSnapshot> ComponentRead::describe() const { return ui_.describe(id_); }
Result ComponentRead::available(bool ignoreRendererFailure) const { return ui_.available(id_, ignoreRendererFailure); }
Result ComponentRead::configurationAccess(bool readOnly) const { return ui_.configurationAccess(id_, readOnly); }
Result ComponentRead::focusable() const {
    if (const auto* current = ui_.find(id_)) return ui_.focusable(*current);
    return {Status::notFound, std::u16string(componentGone)};
}
Result ComponentRead::invocable() const { return ui_.invocable(id_); }
std::weak_ptr<void> ComponentRead::lifetime() const { return ui_.componentLifetime(id_); }
bool ComponentRead::hasAction() const { return ui_.hasAction(id_); }
bool ComponentRead::inConfirmationGroup() const { return ui_.confirmationMembers_.contains(id_); }
bool ComponentRead::referencedByDialog() const {
    const auto& id = id_;
    return ui_.dialogMember(id) || std::any_of(ui_.dialogs_.begin(), ui_.dialogs_.end(), [&](const auto& entry) {
        return entry.second.initial == id || entry.second.fallback == id || entry.second.nameLabel == id;
    });
}
bool ComponentRead::dispatching() const { return ui_.dispatching_; }
bool ComponentRead::invoking() const { return ui_.invoking_; }
bool ComponentRead::stopped() const { return ui_.stopped(); }
bool ComponentRead::readApplication(std::string_view where, const std::function<void()>& call) const {
    if (ui_.stopped()) return false;
    const auto answered = ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, call);
    return answered && !ui_.stopped();
}
std::optional<Shortcut> ComponentRead::shortcut() const {
    for (const auto& binding : ui_.shortcuts_)
        if (binding.target == id_) return binding.chord;
    return std::nullopt;
}
bool ComponentRead::popupOpen() const { return ui_.popupOpen(id_); }
bool ComponentRead::armed() const { return ui_.pointerArmed_ == id_; }
bool ComponentRead::motionEnabled() const { return ui_.motionEnabled(); }
const ValueDrag* ComponentRead::valueDrag() const {
    return ui_.sliderDrag_ && ui_.sliderDrag_->id == id_ ? &*ui_.sliderDrag_ : nullptr;
}
std::optional<double> ComponentRead::animatedRatio() const { return ui_.sliderAnimatedRatio(id_); }
bool ComponentRead::hasMenu() const {
    const auto* current = ui_.find(id_);
    return current && ui_.hasMenu(*current);
}
bool ComponentRead::rendererFailed() const { return ui_.rendererFailed(); }
Result ComponentRead::availableOption(const OptionValue& value) const { return ui_.availableOption(id_, value); }
std::optional<Id> ComponentRead::eligiblePageMember(const ComponentHandle& handle) const {
    if (kind_ != ComponentKind::tabs && kind_ != ComponentKind::navigationList) return std::nullopt;
    auto member = ui_.layoutId(handle);
    if (!member || ui_.removalPending(*member) || ui_.pageMembers_.contains(*member)) return std::nullopt;
    // Initial tabs may contain dialog members. Navigation lists and later additions exclude them.
    const bool initialTabs = kind_ == ComponentKind::tabs && !ui_.instances_.contains(id_);
    if (!initialTabs && (!ui_.find(*member) || ui_.dialogMember(*member))) return std::nullopt;
    return member;
}
bool ComponentRead::pageHasError(std::size_t page) const {
    for (const auto& [id, message] : ui_.errors_) {
        if (message.empty()) continue;
        const auto member = ui_.pageMembers_.find(id);
        if (member != ui_.pageMembers_.end() && member->second.first == id_ && member->second.second == page) return true;
    }
    return false;
}
bool ComponentRead::focusInPage(std::size_t page) const {
    const auto member = ui_.pageMembers_.find(ui_.focus_);
    return member != ui_.pageMembers_.end() && member->second.first == id_ && member->second.second == page;
}
std::u16string ComponentRead::text() const { return ui_.text(id_); }
std::u16string ComponentRead::labelTargetError() const {
    const auto* label = ui_.find(id_);
    if (!label || label->kind != ComponentKind::label || label->labelKind != LabelKind::error) return {};
    const auto shown = ui_.errors_.find(label->target);
    return shown == ui_.errors_.end() ? std::u16string{} : shown->second;
}
bool ComponentRead::focused() const { return ui_.focused() == id_; }
Result ComponentRead::checkTextFlow(TextAlign align, const UsageError& usage) const { return ui_.checkTextFlow(id_, align, usage); }
Result ComponentRead::checkTextFlow(JustifyMethod method, const UsageError& usage) const { return ui_.checkTextFlow(id_, method, usage); }
Result ComponentRead::checkTextFlow(double multiple, const UsageError& usage) const { return ui_.checkTextFlow(id_, multiple, usage); }
Result ComponentRead::checkTextFlow(int dip, const UsageError& usage) const { return ui_.checkTextFlow(id_, dip, usage); }
const WordBreaker& ComponentRead::dictionary() const { return ui_.dictionary(); }
// The checks that report a use error run application code (the diagnostic callback), which may add components and move this
// one: they keep their own copy of the id.
Result ComponentRead::writableText(const TextFieldState*& field, std::string_view usageOperation) const {
    const Id target = id();
    TextFieldState* state = nullptr;
    auto result = ui_.writable(target, state, usageOperation);
    if (result) field = state;
    return result;
}
Result ComponentRead::writableRichText(const TextFieldState*& field, std::string_view usageOperation) const {
    const Id target = id();
    TextFieldState* state = nullptr;
    auto result = ui_.richWritable(target, state, usageOperation);
    if (result) field = state;
    return result;
}
Result ComponentRead::validateTextValue(std::u16string_view value, std::string_view usageOperation) const {
    const Id target = id();
    return ui_.validateTextValue(target, value, usageOperation);
}
std::optional<Color> ComponentRead::namedColor(std::string_view name) const { return ui_.namedColor(id(), name); }
const PresentationSettings& ComponentRead::settings() const { return ui_.presentation(); }
AppearanceCalls ComponentRead::appearanceCalls(const Appearance& appearance) const { return AppearanceCalls(appearance, ui_); }
int ComponentRead::focusRingWidth(const Appearance& appearance, float scale) const {
    return detail::focusRingWidth(ui_, appearance, scale);
}
InstanceState* ComponentRead::instance() const {
    const auto entry = ui_.instances_.find(id_);
    return entry == ui_.instances_.end() ? nullptr : entry->second.state.get();
}
std::shared_ptr<const InstanceState> ComponentRead::sharedState() const {
    const auto entry = ui_.instances_.find(id_);
    if (entry == ui_.instances_.end()) return nullptr;
    return entry->second.state;
}

Result ComponentWrite::setError(std::u16string message) { return ui_.setError(id(), std::move(message)); }
void ComponentWrite::setReadOnly(bool readOnly) { ui_.setReadOnly(id(), readOnly); }
void ComponentWrite::storeTextFlow(TextAlign align) { ui_.storeTextFlow(id(), align); }
void ComponentWrite::storeTextFlow(JustifyMethod method) { ui_.storeTextFlow(id(), method); }
void ComponentWrite::storeTextFlow(double multiple) { ui_.storeTextFlow(id(), multiple); }
void ComponentWrite::storeTextFlow(int dip) { ui_.storeTextFlow(id(), dip); }
void ComponentWrite::setVerticalScroll(ScrollState& state, int maximum, int columnWidth) {
    ui_.setVerticalScroll(id(), state, maximum, columnWidth);
}
void ComponentWrite::clearVerticalScroll() { ui_.clearVerticalScroll(id()); }
Result ComponentWrite::unsubscribe(std::function<void()> disconnect, std::string_view where) {
    if (disconnect && !ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, disconnect))
        return {Status::failed, u"Unsubscription failed"};
    return {};
}
void ComponentWrite::scheduleFrames() { if (ui_.scheduleFrames) ui_.scheduleFrames(); }
std::uint64_t ComponentWrite::nextFrameRequest() { return ++ui_.nextRequest_; }
// A text field's editing paths run application code (the write-back, the clipboard, the diagnostic callback), which may add
// components and move this one: each keeps its own copy of the id.
Result ComponentWrite::commitReplacement(unsigned first, unsigned last, unsigned length, std::u16string next,
                                         const std::vector<StyleSpan>* inserted, std::optional<Selection> undoSelection) {
    const Id target = id();
    auto* field = ui_.textState(target);
    if (!field) throw std::logic_error("Component has no field state");
    return ui_.commitReplacement(target, *field, first, last, length, std::move(next), inserted, undoSelection);
}
Result ComponentWrite::replaceRange(unsigned first, unsigned last, std::u16string_view insertion,
                                    const std::vector<StyleSpan>* inserted) {
    const Id target = id();
    auto* field = ui_.textState(target);
    if (!field) throw std::logic_error("Component has no field state");
    return ui_.replaceRange(target, *field, first, last, insertion, inserted);
}
Result ComponentWrite::commitStyle(std::vector<StyleSpan> spans) {
    const Id target = id();
    auto* field = ui_.textState(target);
    if (!field) throw std::logic_error("Component has no field state");
    return ui_.commitStyle(target, *field, std::move(spans));
}
Result ComponentWrite::writeSelection(ClipboardAction action) {
    const Id target = id();
    auto* field = ui_.textState(target);
    if (!field) throw std::logic_error("Component has no field state");
    return ui_.writeSelection(target, *field, action);
}
Result ComponentWrite::pasteClipboard() { const Id target = id(); return ui_.pasteClipboard(target); }
Result ComponentWrite::deleteSelection() { const Id target = id(); return ui_.deleteSelection(target); }
Result ComponentWrite::editKey(KeyPress key) { return ui_.editKey(key); }
void ComponentWrite::replaceRich(RichText value) { const Id target = id(); ui_.replaceRich(target, std::move(value)); }
bool ComponentWrite::scrollLinesTo(unsigned first) { return ui_.scrollLinesTo(id(), first); }
void ComponentWrite::settleLines(TextFieldView& view, int textSize, int width) { ui_.settleLines(id(), view, textSize, width); }
void ComponentWrite::setBlurCallback(std::function<void()> callback) {
    if (callback) ui_.blurCallbacks_.insert_or_assign(id(), std::move(callback));
    else ui_.blurCallbacks_.erase(id());
}
void ComponentWrite::enable(bool enabled) { ui_.enable(id(), enabled); }
Result ComponentWrite::focus() { return ui_.focus(id()); }
Result ComponentWrite::invoke() { return ui_.invoke(id()); }
Result ComponentWrite::pullFocus() { return ui_.moveFocus(id()); }
void ComponentWrite::closeOverlays() {
    ui_.closePopup();
    ui_.closeMenu();
}
void ComponentWrite::refreshTooltips() { ui_.refreshTooltips(); }
void ComponentWrite::requestReveal() {
    if (ui_.revealRequested_) ui_.revealRequested_(id());
}
void ComponentWrite::armPointer(std::optional<std::size_t> option, std::optional<OptionValue> value) {
    ui_.armPointer(id(), option, std::move(value));
}
Id ComponentWrite::holdPageMember(const ComponentHandle& member, std::size_t page) {
    if (kind_ != ComponentKind::tabs && kind_ != ComponentKind::navigationList)
        throw std::logic_error("Only a paged component can hold a page member");
    auto key = ui_.layoutId(member).value();  // admitted by eligiblePageMember before applying
    ui_.pageMembers_.emplace(key, std::make_pair(id(), page));
    return key;
}
void ComponentWrite::invalidate() { ui_.invalidate(); }
Result ComponentWrite::notify() { return ui_.notify(); }
void ComponentWrite::openPopup() {
    ui_.closePopup();
    ui_.popupSource_ = id();
}
void ComponentWrite::closePopup() {
    if (ui_.popupSource_ == id()) ui_.closePopup();
}
void ComponentWrite::animate(double from, double to) { ui_.animations_.start(id(), from, to); }
void ComponentWrite::cancelAnimation() { ui_.animations_.cancel(id()); }
Result ComponentWrite::startValueDrag(int x, Rect track, float scale) { return ui_.sliderPointerDown(id(), x, track, scale); }
void ComponentWrite::onBlur(std::function<void()> callback) {
    if (callback) ui_.blurCallbacks_.insert_or_assign(id(), std::move(callback));
    else ui_.blurCallbacks_.erase(id());
}
void ComponentWrite::removeSelf() { ui_.pendingRemovals_.push_back(id()); }
void ComponentWrite::bind(Action action, StopReasonKind failureKind) { ui_.bind(id(), std::move(action), failureKind); }
std::function<void()> ComponentWrite::sourceNotification(std::function<bool()> current) {
    return ui_.sourceNotification(ui_.componentLifetime(id()), id(), nullptr, std::move(current));
}
void ComponentWrite::faultPoint(FaultPoint point) { ui_.faultPoint(point); }
bool ComponentWrite::runApplication(std::string_view where, const std::function<void()>& call) {
    return bool(ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, call));
}
Result ComponentWrite::replaceSubscription(std::function<void()>& disconnect,
                                           const std::function<std::function<void()>()>& subscribe,
                                           const std::function<void()>& install) {
    // Reserve cleanup ownership before subscribe can synchronously stop the UI.
    std::list<std::function<void()>> subscription(1);
    auto subscribed = ui_.callApplication(Contain{}, std::array<bool*, 0>{}, subscribe);
    if (!subscribed) return {Status::failed, u"Subscription failed"};
    subscription.front() = std::move(*subscribed);
    if (ui_.stopped()) {
        if (subscription.front()) ui_.deferredDisconnects_.splice(ui_.deferredDisconnects_.end(), subscription);
        return {Status::failed, {}};
    }
    auto previous = std::exchange(disconnect, std::move(subscription.front()));
    install();
    // The old subscription may still be live after its cancel threw: nothing guarantees valid state any more.
    if (previous && !ui_.callApplication(Stop{"replaceSource: unsubscribe"}, std::array<bool*, 0>{}, previous))
        return {Status::failed, u"Unsubscription failed"};
    return ui_.stopped() ? Result{Status::failed, {}} : Result{};
}
struct ComponentWrite::OperationHold::Scope {
    UiState::OperationScope scope;
    explicit Scope(UiState& ui) : scope(&ui) {}
};
ComponentWrite::OperationHold::OperationHold(ComponentWrite& component) : scope_(new Scope(component.ui_)) {}
ComponentWrite::OperationHold::~OperationHold() noexcept(false) { delete scope_; }
Result ComponentWrite::runAsInput(ErasedOperation operation) {
    const Id self = id();  // as in perform()
    return ui_.runOperation(self, CallChannel::semantic, Operation{operation.name, operation.validate, operation.apply});
}
void ComponentWrite::bindOperation(StopReasonKind failureKind, std::function<OwnedOperation()> make) {
    ui_.bind(id(), [&ui = ui_, id = id(), make = std::move(make)] {
        auto operation = make();
        return ui.runOperation(id, CallChannel::semantic, Operation{operation.name, operation.validate, operation.apply});
    }, failureKind);
}
Result ComponentWrite::perform(ErasedOperation operation) {
    const Id self = id();  // a callback may add components, which moves the record id() refers to
    return ui_.performDeclared(self, Operation{operation.name, operation.validate, operation.apply});
}
template <class Handle> Handle ComponentWrite::handle() { return ui_.handleFor<Handle>(id()); }
template <class Handle> Handle HandleIssuer::handle() const { return ui_.handleFor<Handle>(id_); }
template ButtonHandle ComponentWrite::handle<ButtonHandle>();
template ButtonHandle HandleIssuer::handle<ButtonHandle>() const;
template CheckboxHandle ComponentWrite::handle<CheckboxHandle>();
template CheckboxHandle HandleIssuer::handle<CheckboxHandle>() const;
template DrawingAreaHandle ComponentWrite::handle<DrawingAreaHandle>();
template DrawingAreaHandle HandleIssuer::handle<DrawingAreaHandle>() const;
template DropdownHandle ComponentWrite::handle<DropdownHandle>();
template DropdownHandle HandleIssuer::handle<DropdownHandle>() const;
template LabelHandle ComponentWrite::handle<LabelHandle>();
template LabelHandle HandleIssuer::handle<LabelHandle>() const;
template ListHandle ComponentWrite::handle<ListHandle>();
template ListHandle HandleIssuer::handle<ListHandle>() const;
template NavigationListHandle ComponentWrite::handle<NavigationListHandle>();
template NavigationListHandle HandleIssuer::handle<NavigationListHandle>() const;
template ProgressHandle ComponentWrite::handle<ProgressHandle>();
template ProgressHandle HandleIssuer::handle<ProgressHandle>() const;
template RadioGroupHandle ComponentWrite::handle<RadioGroupHandle>();
template RadioGroupHandle HandleIssuer::handle<RadioGroupHandle>() const;
template SliderHandle ComponentWrite::handle<SliderHandle>();
template SliderHandle HandleIssuer::handle<SliderHandle>() const;
template TabsHandle ComponentWrite::handle<TabsHandle>();
template TabsHandle HandleIssuer::handle<TabsHandle>() const;
template TextFieldHandle ComponentWrite::handle<TextFieldHandle>();
template TextFieldHandle HandleIssuer::handle<TextFieldHandle>() const;
}
