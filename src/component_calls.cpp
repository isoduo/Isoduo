// The calls a component module's typed handle and its Ui::addX make into the shared UI foundation (component_calls.hpp). A
// module sees only the declarations; everything here may use UiState.
#include "component_calls.hpp"
#include "component_type.hpp"
#include "components/slider_state.hpp"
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
    static Result invokeButton(const HandleRef& handle) {
        return UiState::operateRef(handle, true, true, [&] {
            const ComponentIdentity identity(handle.id_, handle.lifetime_);
            return handle.ui_->runButtonInvocation(identity, CallChannel::typed);
        }, componentGone, "ButtonHandle::invoke", false);
    }
    static Result execute(const HandleRef& handle, ErasedOperation operation, std::u16string_view gone) {
        return UiState::operateRef(handle, true, true, [&]() -> Result {
            const ComponentIdentity identity(handle.id_, handle.lifetime_);
            return handle.ui_->runOperation(identity, CallChannel::typed,
                                           Operation{operation.name, operation.validate, operation.apply});
        }, gone, operation.name, false);
    }
    static Result executeDeclaredRead(const HandleRef& handle, ErasedOperation operation) {
        const auto name = operation.name;
        return UiState::operateRef(handle, true, false, [&]() -> Result {
            const ComponentIdentity identity(handle.id_, handle.lifetime_);
            return handle.ui_->runOperation(identity, CallChannel::typed,
                                           Operation{operation.name, operation.validate, operation.apply});
        }, componentGone, name, false);
    }
    static Query<ComponentSnapshot> describeOf(const HandleRef& handle, std::source_location site) {
        return UiState::operateRef(handle, true, false, [&]() -> Query<ComponentSnapshot> {
            return handle.ui_->handleDescribe(handle.id_);
        }, componentGone, site.function_name(), true);
    }
    static InquiryOutcome inquireOutcome(const HandleRef& handle, StepRef<Status(const ComponentRead&)> body,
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
            const auto identity = ui.identityOf(*ui.find(id));
            if (source.read && source.subscribe) {
                std::shared_ptr<const void> installed;
                if (auto access = ui.componentAdmission(identity); !access) return access;
                if (auto access = ui.inspectOriginalInstance(identity, Policy::initialReadSite, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        installed = detail::fieldAt<SliderHandle>(instance).source.installation();
                        return {};
                    }); !access) return access;
                const auto initial = ui.readSource(source.read, Policy::initialReadSite);
                if (!initial) return {Status::failed, u"Source read failed"};
                // Read is application code: it may have removed the component.
                if (auto access = ui.configurationAccess(id); !access) return access;
                std::u16string_view refusal;
                bool stillCurrent = false;
                if (auto access = ui.componentAdmission(identity); !access) return access;
                if (auto access = ui.inspectOriginalInstance(identity, Policy::initialReadSite, [&](const ComponentRead::Instance& instance, bool) -> Result {
                        const auto& field = detail::fieldAt<SliderHandle>(instance);
                        refusal = field.policy.refusal(*initial);
                        stillCurrent = field.source.installation() == installed;
                        return {};
                    }); !access) return access;
                if (!refusal.empty()) return ui.rejectUsage(Policy::sourceConnection, std::u16string(refusal), id);
                // A source connected during the read stays, as it does when the read after installing connects one
                // (FieldConnection::sourceChanged): this call succeeds and leaves nothing to subscribe for.
                if (!stillCurrent) return {};
            }
            return ui.runOperation(identity, CallChannel::typed, sourceOperation<SliderHandle>(source));
        }, componentGone, Policy::sourceConnection, false);
    }
    static Query<ComponentHandle> add(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                                      ConfigCheck configCheck, const Setup& setup, const Check& check) {
        Component component(kind, std::move(config));
        const Id id = component.id;
        std::optional<ComponentHandle> handle;
        const auto created = state->createValidated(id, creationTypeName(kind), [&](bool recheck) -> Result {
            auto admitted = admitCreation(*state, component, operation, configCheck ? configCheck(component) : Result{}, recheck);
            if (!admitted) return admitted;
            if (check)
                if (auto valid = check(ComponentRead(*state, component, ComponentRead::Unadded{})); !valid)
                    return state->rejectUsage(operation, std::move(valid.message), component.id);
            return {};
        }, [&] {
            state->addInstance(std::move(component));
            if (setup) {
                ComponentWrite write(*state, *state->find(id));
                setup(write);
            }
            handle = state->typedHandle(*state->find(id));
        });
        if (!created) return {created.status, created.message, std::nullopt};
        state->invalidate();  // the host may build the component into its next layout
        return {Status::ok, {}, std::move(*handle)};
    }
};
Result invokeButton(const ButtonHandle& handle) { return ComponentCalls::invokeButton(handle); }

Result execute(const HandleRef& handle, ErasedOperation operation, std::u16string_view gone) {
    return ComponentCalls::execute(handle, std::move(operation), gone);
}
Result executeDeclaredRead(const HandleRef& handle, ErasedOperation operation) {
    return ComponentCalls::executeDeclaredRead(handle, std::move(operation));
}
Query<ComponentSnapshot> describeOf(const HandleRef& handle, std::source_location site) {
    return ComponentCalls::describeOf(handle, site);
}
InquiryOutcome inquireOutcome(const HandleRef& handle, StepRef<Status(const ComponentRead&)> body,
                              std::u16string_view gone, std::string_view where) {
    return ComponentCalls::inquireOutcome(handle, body, gone, where);
}
Result connectSliderSource(const HandleRef& handle, Source<int> source) {
    return ComponentCalls::connectSliderSource(handle, std::move(source));
}
Query<ComponentHandle> addComponent(UiState* state, ComponentKind kind, ComponentConfig config, std::string_view operation,
                                    ConfigCheck configCheck, const Setup& setup, const Check& check) {
    return ComponentCalls::add(state, kind, std::move(config), operation, configCheck, setup, check);
}
}
