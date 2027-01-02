// The members of the component context (component_context.hpp) that reach into UiState. Everything here is the shared UI
// foundation speaking for a component; a module sees only the declarations.
#include "component_context.hpp"
#include "component_calls.hpp"
#include "component_type.hpp"
#include "components/text_field_state.hpp"
#include "core_internal.hpp"
#include <algorithm>
#include <stdexcept>

namespace isoduo::detail {
namespace {
Result missingComponent() { return {Status::notFound, std::u16string(componentGone)}; }
}
std::optional<ComponentRead> readOf(UiState& ui, ComponentLookup lookup) {
    if (const auto* component = ui.find(lookup.id)) return ComponentRead(ui, *component);
    return std::nullopt;
}
ComponentRead::ComponentRead(UiState& ui, const Component& component, const Placement* painted)
    : ui_(ui), painted_(painted), identity_(ui.identityOf(component)), kind_(component.kind) {}
bool ComponentRead::hasInstance() const {
    return identity_ && ui_.sameInstance(*identity_);
}
Component& ComponentRead::record() const {
    if (hasInstance()) {
        if (auto* current = ui_.find(id())) return *current;
    }
    if (!removed_) {
        ComponentConfig config;
        config.id = id();
        config.enabled = false;
        config.readOnly = true;
        removed_ = std::make_shared<Component>(kind_, std::move(config));
    }
    return *removed_;
}
std::optional<ComponentSnapshot> ComponentRead::describe() const {
    if (!hasInstance()) return {};
    return ui_.describe(id());
}
Result ComponentRead::available(bool ignoreRendererFailure) const {
    if (ownedByCallingThread(&ui_) && !ui_.stopped() && !hasInstance()) return missingComponent();
    return ui_.available(id(), ignoreRendererFailure);
}
Result ComponentRead::configurationAccess(bool readOnly) const {
    if (ownedByCallingThread(&ui_) && !ui_.stopped() && !hasInstance()) return missingComponent();
    return ui_.configurationAccess(id(), readOnly);
}
Result ComponentRead::focusable() const {
    if (!hasInstance()) return missingComponent();
    if (const auto* current = ui_.find(id())) return ui_.focusable(*current);
    return {Status::notFound, std::u16string(componentGone)};
}
std::weak_ptr<void> ComponentRead::lifetime() const { return hasInstance() ? identity_->lifetime_ : std::weak_ptr<void>{}; }
bool ComponentRead::hasAction() const {
    if (!hasInstance()) return false;
    return ui_.hasAction(id());
}
bool ComponentRead::inConfirmationGroup() const {
    if (!hasInstance()) return false;
    return ui_.confirmationGroups_.owns(id());
}
bool ComponentRead::hasGroupWriteTiming() const {
    return hasInstance() && ui_.confirmationGroups_.hasMember(id());
}
bool ComponentRead::referencedByDialog() const {
    if (!hasInstance()) return false;
    const auto& target = id();
    return ui_.dialogMember(target) || std::any_of(ui_.dialogs_.begin(), ui_.dialogs_.end(), [&](const auto& entry) {
        return entry.second.initial == target || entry.second.fallback == target || entry.second.nameLabel == target;
    });
}
bool ComponentRead::dispatching() const { return ui_.dispatching_; }
bool ComponentRead::invoking() const { return ui_.invoking_; }
bool ComponentRead::stopped() const { return ui_.stopped(); }
bool ComponentRead::readApplication(std::string_view where, const std::function<void()>& call) const {
    if (ui_.stopped() || !hasInstance()) return false;
    const auto answered = ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, call,
                                              sourceStoppedUi_ ? &*sourceStoppedUi_ : nullptr);
    return answered && !ui_.stopped();
}
std::optional<Shortcut> ComponentRead::shortcut() const {
    if (!hasInstance()) return {};
    for (const auto& binding : ui_.shortcuts_)
        if (binding.target == id()) return binding.chord;
    return std::nullopt;
}
bool ComponentRead::popupOpen() const {
    if (!hasInstance()) return false;
    return ui_.popupOpen(id());
}
bool ComponentRead::armed() const {
    if (!hasInstance()) return false;
    return ui_.pointerArmed_ == id();
}
bool ComponentRead::motionEnabled() const { return ui_.motionEnabled(); }
std::optional<ValueDrag> ComponentRead::valueDrag() const {
    if (!hasInstance() || !ui_.sliderDrag_ || ui_.sliderDrag_->id != id()) return std::nullopt;
    return ui_.sliderDrag_;
}
std::optional<double> ComponentRead::animatedRatio() const {
    if (!hasInstance()) return {};
    return ui_.sliderAnimatedRatio(id());
}
bool ComponentRead::hasMenu() const {
    if (!hasInstance()) return false;
    const auto* current = ui_.find(id());
    return current && ui_.hasMenu(*current);
}
bool ComponentRead::rendererFailed() const { return ui_.rendererFailed(); }
Result ComponentRead::availableOption(const OptionValue& value) const {
    if (!hasInstance()) return missingComponent();
    return ui_.availableOption(id(), value);
}
std::optional<Id> ComponentRead::eligiblePageMember(const ComponentHandle& handle) const {
    if (!unadded_ && !hasInstance()) return {};
    if (kind_ != ComponentKind::tabs && kind_ != ComponentKind::navigationList) return std::nullopt;
    auto member = ui_.layoutId(handle);
    if (!member || ui_.removalPending(*member) || ui_.pageMembers_.contains(*member)) return std::nullopt;
    // Initial tabs may contain dialog members. Navigation lists and later additions exclude them.
    const bool initialTabs = kind_ == ComponentKind::tabs && unadded_;
    if (!initialTabs && (!ui_.find(*member) || ui_.dialogMember(*member))) return std::nullopt;
    return member;
}
bool ComponentRead::hasError() const {
    if (!hasInstance()) return false;
    const auto shown = ui_.errors_.find(id());
    return shown != ui_.errors_.end() && !shown->second.empty();
}
bool ComponentRead::pageHasError(std::size_t page) const {
    if (!hasInstance()) return false;
    for (const auto& [memberId, message] : ui_.errors_) {
        if (message.empty()) continue;
        const auto member = ui_.pageMembers_.find(memberId);
        if (member != ui_.pageMembers_.end() && member->second.first == id() && member->second.second == page) return true;
    }
    return false;
}
bool ComponentRead::focusInPage(std::size_t page) const {
    if (!hasInstance()) return false;
    const auto member = ui_.pageMembers_.find(ui_.focus_);
    return member != ui_.pageMembers_.end() && member->second.first == id() && member->second.second == page;
}
std::u16string ComponentRead::text() const {
    if (!hasInstance() || (painted_ && (ui_.stopped() || ui_.retiredComponent(painted_->component)))) return {};
    return ui_.text(id());
}
std::optional<std::u16string> ComponentRead::labelTargetError() const {
    if (!hasInstance()) return {};
    const auto borrow = ui_.borrowComponent("Label::targetError");
    const auto* label = ui_.find(id());
    if (!label || label->kind != ComponentKind::label || label->labelKind != LabelKind::error) return {};
    const auto shown = ui_.errors_.find(label->target);
    return shown == ui_.errors_.end() ? std::u16string{} : shown->second;
}
bool ComponentRead::focused() const {
    if (!hasInstance()) return false;
    return ui_.focused() == id();
}
Result ComponentRead::checkTextFlow(TextAlign align, const UsageError& usage) const {
    if (!hasInstance()) return missingComponent();
    return ui_.checkTextFlow(id(), align, usage);
}
Result ComponentRead::checkTextFlow(JustifyMethod method, const UsageError& usage) const {
    if (!hasInstance()) return missingComponent();
    return ui_.checkTextFlow(id(), method, usage);
}
Result ComponentRead::checkTextFlow(double multiple, const UsageError& usage) const {
    if (!hasInstance()) return missingComponent();
    return ui_.checkTextFlow(id(), multiple, usage);
}
Result ComponentRead::checkTextFlow(int dip, const UsageError& usage) const {
    if (!hasInstance()) return missingComponent();
    return ui_.checkTextFlow(id(), dip, usage);
}
const WordBreaker& ComponentRead::dictionary() const { return ui_.dictionary(); }
// The checks that report a use error run application code (the diagnostic callback), which may add components and move this
// one: they keep their own copy of the id.
Result ComponentRead::writableText(std::string_view usageOperation) const {
    if (!hasInstance()) return missingComponent();
    const Id target = id();
    return ui_.writable(target, usageOperation);
}
Result ComponentRead::writableRichText(std::string_view usageOperation) const {
    if (!hasInstance()) return missingComponent();
    const Id target = id();
    return ui_.richWritable(target, usageOperation);
}
Result ComponentRead::validateTextValue(std::u16string_view value, std::string_view usageOperation) const {
    if (!hasInstance()) return missingComponent();
    const Id target = id();
    return ui_.validateTextValue(target, value, usageOperation);
}
bool ComponentRead::acceptsTextValue(std::u16string_view value) const {
    return validTextValue(configuration(), value);
}
std::optional<Color> ComponentRead::namedColor(std::string_view name) const {
    if (!hasInstance()) return {};
    return ui_.namedColor(id(), name);
}
const PresentationSettings& ComponentRead::settings() const { return ui_.presentation(); }
AppearanceCalls ComponentRead::appearanceCalls(const Appearance& appearance) const { return AppearanceCalls(appearance, ui_, painted_); }
int ComponentRead::focusRingWidth(const Appearance& appearance, float scale) const {
    return detail::focusRingWidth(ui_, appearance, scale, painted_);
}
InstanceState* ComponentRead::instance() const {
    if (!hasInstance()) return nullptr;
    const auto entry = ui_.components_.find(id());
    return !entry ? nullptr : entry->state.get();
}
std::shared_ptr<const InstanceState> ComponentRead::sharedState() const {
    if (!hasInstance()) return nullptr;
    const auto entry = ui_.components_.find(id());
    if (!entry) return nullptr;
    return entry->state;
}

Result ComponentRead::inspectInstance(std::string_view site,
        const std::function<Result(const Instance&, bool readOnly)>& inspect) const {
    if (!identity_) return missingComponent();
    return ui_.inspectOriginalInstance(*identity_, site, inspect);
}
Result ComponentWrite::updateInstance(std::string_view site, const std::function<Result(Instance&)>& update) {
    if (!identity_) return missingComponent();
    return ui_.withComponentWrite(*identity_, site, [&](Component&) {
        Instance current(instance());
        return update(current);
    });
}

Result ComponentWrite::setError(std::u16string message) {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.setError(id(), std::move(message));
}
void ComponentWrite::setReadOnly(bool readOnly) {
    if (!hasInstance()) return;
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return;
    ui_.setReadOnly(id(), readOnly);
}
void ComponentWrite::setVisibleLines(unsigned lines) {
    if (hasInstance()) record().visibleLines = lines;
}
void ComponentWrite::setWritingMode(WritingMode mode) {
    if (!hasInstance() || writingMode() == mode) return;
    record().writingMode = mode;
    invalidate();
}
void ComponentWrite::setVerticalDigits(int digits) {
    if (!hasInstance() || verticalDigits() == digits) return;
    record().verticalDigits = digits;
    invalidate();
}
void ComponentWrite::storeTextFlow(TextAlign align) {
    if (!hasInstance()) return;
    ui_.storeTextFlow(id(), align);
}
void ComponentWrite::storeTextFlow(JustifyMethod method) {
    if (!hasInstance()) return;
    ui_.storeTextFlow(id(), method);
}
void ComponentWrite::storeTextFlow(double multiple) {
    if (!hasInstance()) return;
    ui_.storeTextFlow(id(), multiple);
}
void ComponentWrite::storeTextFlow(int dip) {
    if (!hasInstance()) return;
    ui_.storeTextFlow(id(), dip);
}
void ComponentWrite::setVerticalScroll(ScrollState& state, int maximum, int columnWidth) {
    if (!hasInstance()) return;
    ui_.setVerticalScroll(id(), state, maximum, columnWidth);
}
void ComponentWrite::clearVerticalScroll() {
    if (!hasInstance()) return;
    ui_.clearVerticalScroll(id());
}
Result ComponentWrite::unsubscribe(std::function<void()> disconnect, std::string_view where) {
    if (disconnect && !ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, disconnect))
        return {Status::failed, u"Unsubscription failed"};
    return {};
}
void ComponentWrite::scheduleFrames() {
    if (!hasInstance()) return;
    if (ui_.scheduleFrames) ui_.scheduleFrames();
}
std::uint64_t ComponentWrite::nextFrameRequest() {
    if (!hasInstance()) return 0;
    return ++ui_.nextRequest_;
}
// A text field's editing paths run application code (the write-back, the clipboard, the diagnostic callback), which may add
// components and move this one: each keeps its own copy of the id.
Result ComponentWrite::commitReplacement(unsigned first, unsigned last, unsigned length, std::u16string next,
                                         const std::vector<StyleSpan>* inserted, std::optional<Selection> undoSelection) {
    if (!hasInstance()) return missingComponent();
    return ui_.commitReplacement(*identity_, first, last, length, std::move(next), inserted, undoSelection);
}
Result ComponentWrite::replaceRange(unsigned first, unsigned last, std::u16string_view insertion,
                                    const std::vector<StyleSpan>* inserted) {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.replaceRange(*identity_, first, last, insertion, inserted);
}
Result ComponentWrite::commitStyle(std::vector<StyleSpan> spans) {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.commitStyle(*identity_, std::move(spans));
}
Result ComponentWrite::writeSelection(ClipboardAction action) {
    if (!hasInstance()) return missingComponent();
    return ui_.writeSelection(*identity_, action);
}
Result ComponentWrite::pasteClipboard() {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    const Id target = id(); return ui_.pasteClipboard(target);
}
Result ComponentWrite::deleteSelection() {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    const Id target = id(); return ui_.deleteSelection(target);
}
Result ComponentWrite::editKey(KeyPress key) {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.editKey(key);
}
Result ComponentWrite::replaceRich(RichText value) {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.replaceRich(*identity_, std::move(value));
}
bool ComponentWrite::scrollLinesTo(unsigned first) {
    if (!hasInstance()) return false;
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return false;
    return ui_.scrollLinesTo(id(), first);
}
void ComponentWrite::settleLines(TextFieldView& view, int textSize, int width) {
    if (!hasInstance()) return;
    ui_.settleLines(id(), view, textSize, width);
}
void ComponentWrite::setBlurCallback(std::function<void()> callback) {
    if (!hasInstance()) return;
    if (callback) ui_.blurCallbacks_.insert_or_assign(id(), std::move(callback));
    else ui_.blurCallbacks_.erase(id());
}
void ComponentWrite::enable(bool enabled) {
    if (!hasInstance()) return;
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return;
    ui_.enable(id(), enabled);
}
Result ComponentWrite::focus() {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.focus(id());
}
Result ComponentWrite::invoke() {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.invoke(id());
}
Result ComponentWrite::pullFocus() {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.moveFocus(id());
}
void ComponentWrite::closeOverlays() {
    if (!hasInstance()) return;
    ui_.closePopup();
    ui_.closeMenu();
}
void ComponentWrite::refreshTooltips() {
    if (!hasInstance()) return;
    ui_.refreshTooltips();
}
void ComponentWrite::requestReveal() {
    if (!hasInstance()) return;
    if (ui_.revealRequested_) ui_.revealRequested_(id());
}
void ComponentWrite::armPointer(std::optional<std::size_t> option, std::optional<OptionValue> value) {
    if (!hasInstance()) return;
    ui_.armPointer(id(), option, std::move(value));
}
Id ComponentWrite::holdPageMember(const ComponentHandle& member, std::size_t page) {
    if (!hasInstance()) return {};
    if (kind_ != ComponentKind::tabs && kind_ != ComponentKind::navigationList)
        throw std::logic_error("Only a paged component can hold a page member");
    auto key = ui_.layoutId(member).value();  // admitted by eligiblePageMember before applying
    ui_.pageMembers_.emplace(key, std::make_pair(id(), page));
    return key;
}
void ComponentWrite::invalidate() {
    if (!hasInstance()) return;
    ui_.invalidate();
}
Result ComponentWrite::notify() {
    if (!hasInstance()) return missingComponent();
    return ui_.notify();
}
Result ComponentWrite::openPopup() {
    if (auto access = available(); !access) return access;
    UiState::OperationScope scope(&ui_);
    ui_.closePopup();
    if (auto access = available(); !access) return access;
    if (!focused()) return {Status::busy, u"Focus changed while opening the dropdown"};
    ui_.popupSource_ = id();
    ++ui_.popupRevision_;
    return {};
}
void ComponentWrite::closePopup() {
    if (!hasInstance() || ui_.popupSource_ != id()) return;
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return;
    if (ui_.popupSource_ == id()) ui_.closePopup();
}
void ComponentWrite::animate(double from, double to) {
    if (!hasInstance()) return;
    ui_.animations_.start(id(), from, to);
}
void ComponentWrite::cancelAnimation() {
    if (!hasInstance()) return;
    ui_.animations_.cancel(id());
}
Result ComponentWrite::startValueDrag(int x, Rect track, float scale) {
    if (!hasInstance()) return missingComponent();
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return missingComponent();
    return ui_.sliderPointerDown(id(), x, track, scale);
}
void ComponentWrite::onBlur(std::function<void()> callback) {
    if (!hasInstance()) return;
    if (callback) ui_.blurCallbacks_.insert_or_assign(id(), std::move(callback));
    else ui_.blurCallbacks_.erase(id());
}
void ComponentWrite::removeSelf() {
    if (!hasInstance()) return;
    ui_.operations_.requestRemoval(id());
}
void ComponentWrite::bind(Action action, StopReasonKind failureKind) {
    if (!hasInstance()) return;
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return;
    ui_.bind(id(), std::move(action), failureKind);
}
std::function<void()> ComponentWrite::sourceNotification(std::function<bool()> current,
                                                         void (*changed)(ComponentWrite&)) {
    if (!hasInstance()) return {};
    return ui_.sourceNotification(identity_->lifetime_, id(), std::move(current), changed);
}
void ComponentWrite::faultPoint(FaultPoint point) {
    if (!hasInstance()) return;
    ui_.faultPoint(point);
}
bool ComponentWrite::runApplication(std::string_view where, const std::function<void()>& call) {
    if (!hasInstance()) return false;
    return bool(ui_.callApplication(Stop{where}, std::array<bool*, 0>{}, call));
}
Result ComponentWrite::completeSourceInstallation(std::string_view site, const std::function<Result(Instance&)>& publish) {
    if (ui_.stopped()) return {Status::failed, {}};
    if (!hasInstance()) return missingComponent();
    const auto borrow = ui_.borrowComponent(site);
    Instance current(instance());
    return publish(current);
}
Result ComponentWrite::replaceSubscription(const std::function<std::function<void()>()>& subscribe,
                                           const PublishSubscription& publish) {
    if (!hasInstance()) return missingComponent();
    // Reserve cleanup ownership before subscribe can synchronously stop the UI.
    std::list<std::function<void()>> subscription(1);
    auto subscribed = ui_.callApplication(Contain{}, std::array<bool*, 0>{}, subscribe);
    if (!subscribed) return {Status::failed, u"Subscription failed"};
    subscription.front() = std::move(*subscribed);
    if (ui_.stopped()) {
        if (subscription.front()) ui_.deferredDisconnects_.splice(ui_.deferredDisconnects_.end(), subscription);
        return {Status::failed, {}};
    }
    if (!hasInstance()) {
        auto canceled = unsubscribe(std::move(subscription.front()), "replaceSource: unsubscribe");
        return canceled ? missingComponent() : canceled;
    }
    // Publishing can throw before it takes the subscription, which then ends with the UI.
    bool returned = false;
    const ScopeExit keep{[&] {
        if (!returned && subscription.front()) ui_.deferredDisconnects_.splice(ui_.deferredDisconnects_.end(), subscription);
    }};
    std::function<void()> previous;
    auto result = publish(subscription.front(), previous);
    returned = true;
    if (!result) {
        auto canceled = unsubscribe(std::move(subscription.front()), "replaceSource: unsubscribe");
        return canceled ? result : canceled;
    }
    // The old subscription may still be live after its cancel threw: nothing guarantees valid state any more.
    if (auto canceled = unsubscribe(std::move(previous), "replaceSource: unsubscribe"); !canceled)
        return canceled;
    return ui_.stopped() ? Result{Status::failed, {}} : Result{};
}
struct ComponentWrite::OperationHold::Scope {
    UiState::OperationScope scope;
    explicit Scope(UiState& ui) : scope(&ui) {}
};
ComponentWrite::OperationHold::OperationHold(ComponentWrite& component) : scope_(new Scope(component.ui_)) {}
ComponentWrite::OperationHold::~OperationHold() noexcept(false) { delete scope_; }
Result ComponentWrite::runAsInput(ErasedOperation operation) {
    if (!identity_) return missingComponent();
    return ui_.runOperation(*identity_, CallChannel::semantic, Operation{operation.name, operation.validate, operation.apply});
}
void ComponentWrite::bindOperation(StopReasonKind failureKind, std::function<OwnedOperation()> make) {
    if (!hasInstance()) return;
    UiState::OperationScope scope(&ui_);
    if (!hasInstance()) return;
    ui_.bind(id(), [&ui = ui_, identity = *identity_, make = std::move(make)] {
        if (auto access = ui.componentAdmission(identity); !access) return access;
        auto operation = make();
        return ui.runOperation(identity, CallChannel::semantic, Operation{operation.name, operation.validate, operation.apply});
    }, failureKind);
}
Result ComponentWrite::perform(ErasedOperation operation) {
    if (!identity_) return missingComponent();
    return ui_.performDeclared(*identity_, Operation{operation.name, operation.validate, operation.apply});
}
template <class Handle> Handle ComponentWrite::handle() {
    if (!hasInstance()) return {};
    return ui_.handleFor<Handle>(id());
}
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
