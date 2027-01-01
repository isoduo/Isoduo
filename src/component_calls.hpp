#pragma once
// The calls a component module's typed handle and its Ui::addX make into the shared UI foundation (ADR 0024). A handle
// method names no UiState: it hands the foundation its whole handle (*this, seen there as a HandleRef) and a declared
// operation, and the foundation runs it. The operation's steps are type-erased (ErasedOperation), so no template here
// needs the definition of UiState; everything is defined in component_calls.cpp.
//
// A handle's base is private and befriends only its own kind and UiState, so the foundation reads the parts
// (UiState::partsOf) and a module never names them: `detail::execute(*this, operation)`.
#include "component_context.hpp"
#include "public_operation.hpp"
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace isoduo::detail {
void setComposition(EditSession& session, std::u16string value, unsigned caret) noexcept;
std::u16string compositionText(const EditSession& session);
// Pasted text with every line break (CRLF, CR or LF) written as `lineBreak`. Defined in text_editing.cpp.
std::u16string normalizePaste(std::u16string_view text, char16_t lineBreak);
// Whether a text field's initial value, visible lines and rich flag are admissible (the rule of Ui::addTextField and of a field supplied as data).
bool validTextField(const Component& component);
// A multi-line box is at least one line tall; the upper bound only keeps layout arithmetic sane.
inline constexpr unsigned maxVisibleLines = 1000;
// Whether a text field of this configuration can hold this text.
bool validTextValue(const ComponentConfig& component, std::u16string_view text);
// Whether items have distinct nonempty IDs, as every list of options needs.
bool validOptionIds(const std::vector<OptionItem>& items);
// The notFound texts of a handle whose lifetime has ended. Each operation keeps the text it has always given (#94
// decision 7): component handles, context menus and most others say componentGone, dialogs and tooltips uiGone, and
// ListHandle::focus(OptionValue) answers without text (goneWithoutText).
inline constexpr std::u16string_view componentGone = u"Component no longer exists";
inline constexpr std::u16string_view goneWithoutText = u"";

struct ComponentCalls;
// The parts of a typed handle the foundation needs to run an operation on its component. It borrows them: it lives no
// longer than the handle, and a handle is never copied to make one. A module can make one only from a whole handle, and
// reads nothing from it.
class HandleRef {
public:
    // A component's typed handle. Defined, and instantiated for each component kind, in component_calls.cpp.
    template <class Handle> HandleRef(const Handle& handle);
private:
    friend class UiState;
    friend struct ComponentCalls;
    HandleRef(UiState* state, const std::weak_ptr<void>& alive, const std::string& target) : ui_(state), lifetime_(alive), id_(target) {}
    UiState* ui_;
    const std::weak_ptr<void>& lifetime_;
    const std::string& id_;
};
// Checked by every module's compile: code outside HandleRef's friends cannot name its UiState pointer. It is checked here,
// not in component_wall.hpp, because nothing under src/components/ may name ui_ (CTest include_boundary).
namespace wall {
template <class T> inline constexpr bool exposesUiPointer = requires(T& value) { value.ui_; };
}
static_assert(!wall::exposesUiPointer<HandleRef>, "A component module can read the UiState pointer out of a HandleRef (ADR 0024)");

// A typed handle's declared operation: liveness, then the executor on its component (check, semantic capture, check again,
// apply). `gone` is what a handle of a removed component answers (the usual text unless the operation says otherwise).
Result execute(const HandleRef& handle, ErasedOperation operation, std::u16string_view gone = componentGone);
// Button invocation runs the shared scoped declaration without exposing a legacy context to the module.
Result invokeButton(const ButtonHandle& handle);
// The same for a declared read, which needs no access to change anything: the Result of its steps (see executeRead).
Result executeDeclaredRead(const HandleRef& handle, ErasedOperation operation);
// The same for a declared read: it answers a Query, with the value the apply step left in `answer`.
template <class Value>
Query<Value> executeRead(const HandleRef& handle, const Value& answer, ErasedOperation operation) {
    auto result = executeDeclaredRead(handle, std::move(operation));
    if (!result) return {result.status, std::move(result.message), std::nullopt};
    return {Status::ok, {}, answer};
}
// A typed handle's description, as the handle's describe() answers it; a handle's own describe() is this call.
Query<ComponentSnapshot> describeOf(const HandleRef& handle, std::source_location site = std::source_location::current());
// What a query about a component answers when its body did not run: the refusal, or the failure of the boundary around it.
struct InquiryOutcome {
    Status status = Status::ok;
    std::u16string message;
};
// Runs `body` (which answers the status of what it produced) with the read layer of the handle's component, inside the
// handle's operation scope. The outcome is the body's own status when it ran, else why it did not.
InquiryOutcome inquireOutcome(const HandleRef& handle, StepRef<Status(const ComponentRead&)> body,
                              std::u16string_view gone, std::string_view where);
// A typed handle's query about its component: `body` takes the read layer of the component context and answers a Query.
template <class Body, class R = std::invoke_result_t<Body&, const ComponentRead&>>
R inquire(const HandleRef& handle, Body&& body, std::u16string_view gone = componentGone,
          std::source_location site = std::source_location::current()) {
    static_assert(!std::is_same_v<R, Result>, "a query answers a Query; a Result is an operation, which execute runs");
    std::optional<R> answer;
    auto outcome = inquireOutcome(handle, [&](const ComponentRead& c) {
        answer.emplace(body(c));
        return answer->status;
    }, gone, site.function_name());
    if (answer && answer->status == outcome.status) return std::move(*answer);
    return {outcome.status, std::move(outcome.message), std::nullopt};
}
// A typed handle's connectSource() for the slider, whose engine reads and validates the initial value before the semantic
// capture and then runs the shared declaration.
Result connectSliderSource(const HandleRef& handle, Source<int> source);

// Creation checks the configuration during admission, then checks application data against the UI on its thread.
// Setup runs only after the component and its instance have been installed.
using ConfigCheck = Result (*)(const Component&);
using Setup = std::function<void(ComponentWrite&)>;
using Check = std::function<Result(const ComponentRead&)>;
Query<ComponentHandle> addComponent(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                                    ConfigCheck configCheck, const Setup& setup, const Check& check);

// Keep the original callables until the boundary is active: converting a captured lambda to std::function can allocate.
// The boundary also covers extracting the typed handle from the result.
template <class Handle, class SetupStep = Setup, class CheckStep = Check>
Query<Handle> add(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                  SetupStep setup = {}, CheckStep check = {}, ConfigCheck configCheck = nullptr) {
    return publicBoundary(state, [&]() -> Query<Handle> {
        auto created = addComponent(state, kind, std::move(config), operation, configCheck, setup, check);
        if (!created) return {created.status, std::move(created.message), std::nullopt};
        return {Status::ok, {}, std::get<Handle>(std::move(*created.value))};
    }, operation);
}
template <class Handle>
Query<Handle> addChecked(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                         ConfigCheck check) {
    return add<Handle>(state, kind, std::move(config), operation, {}, {}, check);
}
}
