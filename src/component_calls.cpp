// The calls a component module's typed handle and its Ui::addX make into the shared UI foundation (component_calls.hpp). A
// module sees only the declarations; everything here may use UiState.
#include "component_calls.hpp"
#include "component_type.hpp"
#include "core_internal.hpp"

namespace isoduo::detail {
template <class Handle> HandleRef::HandleRef(const Handle& handle) : HandleRef(UiState::partsOf(handle)) {}
template HandleRef::HandleRef(const ButtonHandle&);
template HandleRef::HandleRef(const CheckboxHandle&);
template HandleRef::HandleRef(const DrawingAreaHandle&);
template HandleRef::HandleRef(const DropdownHandle&);
template HandleRef::HandleRef(const LabelHandle&);
template HandleRef::HandleRef(const ListHandle&);
template HandleRef::HandleRef(const NavigationListHandle&);
template HandleRef::HandleRef(const ProgressHandle&);
template HandleRef::HandleRef(const RadioGroupHandle&);
template HandleRef::HandleRef(const SliderHandle&);
template HandleRef::HandleRef(const TabsHandle&);
template HandleRef::HandleRef(const TextFieldHandle&);

// The foundation's side of every call: a friend of UiState, so the free functions below need no friendship of their own.
struct ComponentCalls {
    static Result execute(const HandleRef& handle, ErasedOperation operation, std::u16string_view gone) {
        return UiState::operateRef(handle, true, true, [&]() -> Result {
            return handle.ui_->runOperation(handle.id_, CallChannel::typed,
                                           Operation{operation.name, operation.validate, operation.apply});
        }, gone, operation.name, false);
    }
    static Result executeDeclaredRead(const HandleRef& handle, ErasedOperation operation) {
        const auto name = operation.name;
        return UiState::operateRef(handle, true, false, [&]() -> Result {
            return handle.ui_->runOperation(handle.id_, CallChannel::typed,
                                           Operation{operation.name, operation.validate, operation.apply});
        }, componentGone, name, false);
    }
    static Query<ComponentSnapshot> describeOf(const HandleRef& handle, std::source_location site) {
        return UiState::operateRef(handle, true, false, [&]() -> Query<ComponentSnapshot> {
            return handle.ui_->handleDescribe(handle.id_);
        }, componentGone, site.function_name(), true);
    }
    static InquiryOutcome inquireOutcome(const HandleRef& handle, const std::function<Status(const ComponentRead&)>& body,
                                         std::u16string_view gone, std::string_view where) {
        return UiState::operateRef(handle, true, false, [&]() -> InquiryOutcome {
            const Component* component = handle.ui_->find(handle.id_);
            if (!component) throw std::logic_error("Component has no record");
            return {body(ComponentRead(*handle.ui_, *component)), {}};
        }, gone, where, true);
    }
    static Result connectSliderSource(const HandleRef& handle, Source<int> source) {
        using Policy = FieldPolicy<SliderHandle>;
        return UiState::operateRef(handle, true, true, [&]() -> Result {
            UiState& ui = *handle.ui_;
            const auto& id = handle.id_;
            // The initial value is read before the semantic capture, and only for a source that is otherwise admitted.
            if (auto access = ui.configurationAccess(id); !access) return access;
            if (source.read && source.subscribe) {
                const auto initial = ui.readSource(source.read, Policy::initialReadSite);
                if (!initial) return {Status::failed, u"Source read failed"};
                // Read is application code: it may have removed the component.
                if (handle.lifetime_.expired()) return {Status::notFound, std::u16string(componentGone)};
                if (auto access = ui.configurationAccess(id); !access) return access;
                const auto refusal = ui.fieldAt<SliderHandle>(id).policy.refusal(*initial);
                if (!refusal.empty()) return ui.rejectUsage(Policy::sourceConnection, std::u16string(refusal), id);
            }
            return ui.runOperation(id, CallChannel::typed, sourceOperation<SliderHandle>(source));
        }, componentGone, Policy::sourceConnection, false);
    }
    static Query<ComponentHandle> add(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                                      Result extra, const Setup& setup, const Check& check) {
        return publicBoundary(state, [&]() -> Query<ComponentHandle> {
            Component component(kind, std::move(config));
            if (auto admitted = admitCreation(*state, component, operation, std::move(extra)); !admitted)
                return {admitted.status, std::move(admitted.message), std::nullopt};
            if (check) {
                // Only after admission: the application's data are checked against this UI's components, on its thread.
                if (auto valid = check(ComponentRead(*state, component)); !valid) {
                    auto refused = state->rejectUsage(operation, std::move(valid.message), component.id);
                    return {refused.status, std::move(refused.message), std::nullopt};
                }
            }
            UiState::CreationScope scope(*state, component);
            const Id id = state->addInstance(std::move(component));
            if (setup) {
                ComponentWrite write(*state, *state->find(id));
                setup(write);
            }
            return {Status::ok, {}, componentType(state->find(id)->kind).handle(ComponentRead(*state, *state->find(id)))};
        }, operation);
    }
    static Query<ComponentHandle> addChecked(UiState* state, ComponentKind kind, ComponentConfig config,
                                             std::string_view operation, const std::function<Result(const Component&)>& check) {
        return publicBoundary(state, [&]() -> Query<ComponentHandle> {
            Component component(kind, std::move(config));
            if (auto admitted = admitCreation(*state, component, operation, check(component)); !admitted)
                return {admitted.status, std::move(admitted.message), std::nullopt};
            UiState::CreationScope scope(*state, component);
            const Id id = state->addInstance(std::move(component));
            return {Status::ok, {}, componentType(state->find(id)->kind).handle(ComponentRead(*state, *state->find(id)))};
        }, operation);
    }
};
Result execute(const HandleRef& handle, ErasedOperation operation, std::u16string_view gone) {
    return ComponentCalls::execute(handle, std::move(operation), gone);
}
Result executeDeclaredRead(const HandleRef& handle, ErasedOperation operation) {
    return ComponentCalls::executeDeclaredRead(handle, std::move(operation));
}
Query<ComponentSnapshot> describeOf(const HandleRef& handle, std::source_location site) {
    return ComponentCalls::describeOf(handle, site);
}
InquiryOutcome inquireOutcome(const HandleRef& handle, const std::function<Status(const ComponentRead&)>& body,
                              std::u16string_view gone, std::string_view where) {
    return ComponentCalls::inquireOutcome(handle, body, gone, where);
}
Result connectSliderSource(const HandleRef& handle, Source<int> source) {
    return ComponentCalls::connectSliderSource(handle, std::move(source));
}
Query<ComponentHandle> addComponent(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                                    Result extra, const Setup& setup, const Check& check) {
    return ComponentCalls::add(state, kind, std::move(config), operation, std::move(extra), setup, check);
}
Query<ComponentHandle> addCheckedComponent(UiState* state, ComponentKind kind, ComponentConfig config,
                                           std::string_view operation, const std::function<Result(const Component&)>& check) {
    return ComponentCalls::addChecked(state, kind, std::move(config), operation, check);
}
}
