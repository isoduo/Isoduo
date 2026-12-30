#include <cstdio>
#include "utf.hpp"
#include "uia_provider.hpp"
#include "isoduo/semantics.hpp"
#include "core_types.hpp"
#include "semantic_panel.hpp"
#include "component_type.hpp"
#include "rich_text.hpp"
#include "renderer.hpp"
#include "isoduo/layout.hpp"
#include <objbase.h>
#include <UIAutomation.h>
#include <atomic>
#include <cmath>
#include <limits>
#include <iterator>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <algorithm>
#include <functional>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <thread>
#include <utility>

namespace isoduo::detail {
namespace {
HRESULT statusHr(Status s) {
    switch (s) {
    case Status::ok: return S_OK;
    case Status::notFound: return UIA_E_ELEMENTNOTAVAILABLE;
    case Status::disabled: return UIA_E_ELEMENTNOTENABLED;
    case Status::invalidValue: return E_INVALIDARG;
    case Status::notSupported: return UIA_E_NOTSUPPORTED;
    case Status::failed: return E_FAIL;
    case Status::wrongThread: OutputDebugStringW(L"Isoduo UIA: unexpected wrong thread\n"); return E_FAIL;
    default: return UIA_E_INVALIDOPERATION;
    }
}
class Provider;
IUnknown* makeSelectionProvider(Provider*);
// Error reporting and the event worker must be able to acquire their locks
// without throwing through a thread entry point or a COM boundary.
class UiaMutex {
public:
    UiaMutex() = default;
    UiaMutex(const UiaMutex&) = delete;
    UiaMutex& operator=(const UiaMutex&) = delete;
    void lock() noexcept { AcquireSRWLockExclusive(&lock_); }
    void unlock() noexcept { ReleaseSRWLockExclusive(&lock_); }
private:
    SRWLOCK lock_ = SRWLOCK_INIT;
};
// UIA can reenter the provider, so raise outside the UI thread. One draining
// worker preserves semantic event order without blocking host shutdown.
struct EventQueue : std::enable_shared_from_this<EventQueue> {
    UiaMutex mutex;
    std::deque<std::function<void()>> pending;
    const std::function<void(std::exception_ptr)> onError;
    bool running = false;
    explicit EventQueue(std::function<void(std::exception_ptr)> report) : onError(std::move(report)) {}
    void post(std::function<void()> action) {
        std::lock_guard lock(mutex); pending.push_back(std::move(action));
        if (running) return;
        running = true;
        std::thread([self = shared_from_this()] {
            auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            for (;;) {
                std::function<void()> next;
                { std::lock_guard guard(self->mutex);
                  if (self->pending.empty()) { self->running = false; break; }
                  next = std::move(self->pending.front()); self->pending.pop_front(); }
                try { next(); }
                catch (...) { self->onError(std::current_exception()); }
            }
            if (SUCCEEDED(init)) CoUninitialize();
        }).detach();
    }
};
struct Request {
    std::mutex mutex; std::condition_variable changed;
    enum class State { waiting, running, done, abandoned } state = State::waiting;
    std::function<HRESULT()> action; HRESULT result = E_FAIL;
};
}
struct UiaBridge::Impl : std::enable_shared_from_this<UiaBridge::Impl> {
    Ui* ui; std::function<const Frame&()> frame; HWND hwnd; DWORD thread; UiaMutex mutex; std::atomic<bool> alive = true, identityAvailable = true;
    std::deque<std::shared_ptr<Request>> queue;
    std::shared_ptr<EventQueue> events, focusEvents, structureEvents, overlayEvents, textEvents;
    std::vector<Provider*> providers;
    Subscription subscription;
    bool observing = false;
    HRESULT comInit = E_FAIL;
    RendererTestHooks* hooks;
    std::optional<InternalError> internalError;
    explicit Impl(Ui& u, HWND w, std::function<const Frame&()> f, RendererTestHooks* testHooks)
        : ui(&u), frame(std::move(f)), hwnd(w), thread(GetCurrentThreadId()), hooks(testHooks) {}

    void scheduleInternalError(const char* where, std::exception_ptr exception) noexcept {
        std::lock_guard lock(mutex);
        if (!alive || internalError) return;
        internalError.emplace(InternalError{where, std::move(exception)});
        // close() retires this HWND under the same mutex before tearing down the bridge.
        if (!PostMessageW(hwnd, uiaDispatchMessage, 0, 0))
            OutputDebugStringW(L"Isoduo UIA: could not post the internal error to the window thread\n");
    }

    HRESULT providerFailure() noexcept {
        scheduleInternalError("UIA provider", std::current_exception());
        return E_FAIL;
    }

    // The one handler for every UIA COM method: an exception must not cross into UIA, so it becomes E_FAIL and an
    // internal error the window thread stops on.
    template<class Action>
    HRESULT invokeProvider(Action&& action) noexcept {
        try { return action(); }
        catch (...) { return providerFailure(); }
    }

    template<class Action>
    HRESULT call(Action action) noexcept try {
        if (GetCurrentThreadId() == thread) {
            if (!alive) return UIA_E_ELEMENTNOTAVAILABLE;
            return invokeProvider(action);
        }
        auto request = std::make_shared<Request>(); request->action = std::move(action);
        {
            std::lock_guard lock(mutex);
            if (!alive) return UIA_E_ELEMENTNOTAVAILABLE;
            queue.push_back(request);
            if (!PostMessageW(hwnd, uiaDispatchMessage, 0, 0)) { queue.pop_back(); return UIA_E_ELEMENTNOTAVAILABLE; }
        }
        std::unique_lock lock(request->mutex);
        if (!request->changed.wait_for(lock, std::chrono::milliseconds(1000), [&] { return request->state != Request::State::waiting; })) {
            request->state = Request::State::abandoned; return UIA_E_TIMEOUT;
        }
        request->changed.wait(lock, [&] { return request->state == Request::State::done; });
        return request->result;
    } catch (...) {
        return providerFailure();
    }
    void dispatch() {
        for (;;) {
            std::shared_ptr<Request> request;
            {
                std::lock_guard lock(mutex);
                if (queue.empty() || (alive && internalError)) break;
                request = queue.front();
                queue.pop_front();
            }
            { std::lock_guard lock(request->mutex); if (request->state == Request::State::abandoned) continue; request->state = Request::State::running; }
            const HRESULT hr = alive ? invokeProvider(request->action) : UIA_E_ELEMENTNOTAVAILABLE;
            { std::lock_guard lock(request->mutex); request->result = hr; request->state = Request::State::done; }
            request->changed.notify_all();
        }
    }
    Provider* provider(const NodeRef& ref, std::optional<std::uint64_t> instance = {});
    Query<NodeSnapshot> eventNode(const SemanticEvent& event) const {
        if (event.instance) return detail::SemanticPanel::getExisting(*ui, event.ref, *event.instance);
        return ui->semantics().get(event.ref);
    }
    bool effectiveEnabled(const NodeSnapshot& node) const {
        if (!node.enabled) return false;
        if (node.ref.item) {
            const auto parent = detail::SemanticPanel::getExisting(*ui, {node.ref.id}, node.instance);
            return parent && parent.get()->enabled;
        }
        return true;
    }
    void observe();
};
namespace {
int controlType(Role r) {
    switch (r) {
    case Role::textField: return UIA_EditControlTypeId;
    case Role::button: return UIA_ButtonControlTypeId;
    case Role::label: return UIA_TextControlTypeId;
    case Role::checkbox: return UIA_CheckBoxControlTypeId;
    case Role::radioGroup: return UIA_GroupControlTypeId;
    case Role::radioOption: return UIA_RadioButtonControlTypeId;
    case Role::slider: return UIA_SliderControlTypeId;
    case Role::dropdown: return UIA_ComboBoxControlTypeId;
    case Role::dropdownOption: case Role::listItem: return UIA_ListItemControlTypeId;
    case Role::list: return UIA_ListControlTypeId;
    case Role::tabs: return UIA_TabControlTypeId;
    case Role::tabItem: return UIA_TabItemControlTypeId;
    case Role::drawingArea: return UIA_ImageControlTypeId;
    case Role::progress: return UIA_ProgressBarControlTypeId;
    case Role::dialog: return UIA_WindowControlTypeId;
    case Role::tooltip: return UIA_ToolTipControlTypeId;
    case Role::menu: return UIA_MenuControlTypeId;
    case Role::menuItem: return UIA_MenuItemControlTypeId;
    case Role::menuSeparator: return UIA_SeparatorControlTypeId;
    }
    return UIA_CustomControlTypeId;
}
BSTR bstr(std::u16string_view s) { return SysAllocStringLen(reinterpret_cast<const wchar_t*>(s.data()), static_cast<UINT>(s.size())); }
BSTR bstrId(const std::string& s) { return bstr(utf16FromUtf8(s)); }
class Provider final : public IRawElementProviderSimple, public IRawElementProviderFragment, public IRawElementProviderFragmentRoot, public IInvokeProvider, public IToggleProvider, public ISelectionItemProvider, public IExpandCollapseProvider, public IRangeValueProvider, public IWindowProvider, public IValueProvider, public ITextProvider, public IScrollProvider {
    std::atomic<ULONG> refs_{1};
public:
    std::shared_ptr<UiaBridge::Impl> ctx; NodeRef ref; int serial; std::uint64_t instance; std::atomic<bool> valid = true, disconnecting = false;
    Provider(std::shared_ptr<UiaBridge::Impl> c, NodeRef r, int n, std::uint64_t generation) : ctx(std::move(c)), ref(std::move(r)), serial(n), instance(generation) {}
    bool root() const { return ref.id.empty(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER; *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == __uuidof(IRawElementProviderFragment)) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (iid == __uuidof(IRawElementProviderFragmentRoot) && root()) *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (iid == __uuidof(IInvokeProvider)) *out = static_cast<IInvokeProvider*>(this);
        else if (iid == __uuidof(IToggleProvider)) *out = static_cast<IToggleProvider*>(this);
        else if (iid == __uuidof(ISelectionItemProvider)) *out = static_cast<ISelectionItemProvider*>(this);
        else if (iid == __uuidof(IExpandCollapseProvider)) *out = static_cast<IExpandCollapseProvider*>(this);
        else if (iid == __uuidof(IRangeValueProvider)) *out = static_cast<IRangeValueProvider*>(this);
        else if (iid == __uuidof(IWindowProvider)) *out = static_cast<IWindowProvider*>(this);
        else if (iid == __uuidof(IValueProvider)) *out = static_cast<IValueProvider*>(this);
        else if (iid == __uuidof(ITextProvider)) *out = static_cast<ITextProvider*>(this);
        else if (iid == __uuidof(IScrollProvider)) *out = static_cast<IScrollProvider*>(this);
        if (!*out) return E_NOINTERFACE; AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { auto n = --refs_; if (!n) delete this; return n; }
    HRESULT check() {
        if (!valid || !ctx->alive) return UIA_E_ELEMENTNOTAVAILABLE;
        if (root()) return S_OK;
        return statusHr(readNode().status);
    }
    Query<NodeSnapshot> readNode() const {
        if (!valid || !ctx->alive) return {Status::notFound, {}, {}};
        return detail::SemanticPanel::getExisting(*ctx->ui, ref, instance);
    }
    Result performExisting(Verb verb, Argument argument = {}) {
        if (!valid || !ctx->alive) return {Status::notFound, {}};
        return detail::SemanticPanel::performExisting(*ctx->ui, ref, instance, verb, std::move(argument));
    }
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* o) override {
        if (!o) return E_POINTER;
        if ((!valid || !ctx->alive) && !disconnecting) return UIA_E_ELEMENTNOTAVAILABLE;
        *o = ProviderOptions_ServerSideProvider; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID id, IUnknown** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr;
            auto result = std::make_shared<IUnknown*>(nullptr); AddRef();
            auto hr = ctx->call([this, id, result] { if (root()) return check();
                auto n = readNode(); if (!n) return statusHr(n.status); if (id == UIA_InvokePatternId && (n.get()->role == Role::button || n.get()->role == Role::menuItem)) *result = static_cast<IInvokeProvider*>(this);
                if (id == UIA_TogglePatternId && n.get()->role == Role::checkbox) *result = static_cast<IToggleProvider*>(this);
                if (id == UIA_WindowPatternId && n.get()->role == Role::dialog) *result = static_cast<IWindowProvider*>(this);
                if (id == UIA_RangeValuePatternId && (n.get()->role == Role::slider || n.get()->role == Role::progress)) *result = static_cast<IRangeValueProvider*>(this);
                if (id == UIA_ExpandCollapsePatternId && n.get()->role == Role::dropdown) *result = static_cast<IExpandCollapseProvider*>(this);
                if (id == UIA_SelectionPatternId && (n.get()->role == Role::radioGroup || n.get()->role == Role::dropdown || n.get()->role == Role::list || n.get()->role == Role::tabs)) { *result = makeSelectionProvider(this); return *result ? S_OK : E_OUTOFMEMORY; }
                if (id == UIA_SelectionItemPatternId && (n.get()->role == Role::radioOption || n.get()->role == Role::dropdownOption || n.get()->role == Role::listItem || n.get()->role == Role::tabItem)) *result = static_cast<ISelectionItemProvider*>(this);
                if (id == UIA_ValuePatternId && n.get()->role == Role::textField) *result = static_cast<IValueProvider*>(this);
                if (id == UIA_TextPatternId && n.get()->role == Role::textField) *result = static_cast<ITextProvider*>(this);
                if (id == UIA_ScrollPatternId && n.get()->role == Role::textField && n.get()->scroll) *result = static_cast<IScrollProvider*>(this);
                if (*result) (*result)->AddRef(); return S_OK; }); Release();
            if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID id, VARIANT* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; VariantInit(out); auto result = std::make_shared<VARIANT>(); VariantInit(result.get()); AddRef();
            auto hr = ctx->call([this, id, result] { if (root()) return check();
                auto n = readNode(); if (!n) return statusHr(n.status); auto& v = *result;
                if (id == UIA_AutomationIdPropertyId) { v.bstrVal=bstrId(ref.item ? ref.item->id : ref.id); v.vt=VT_BSTR; }
                else if (id == UIA_NamePropertyId || id == UIA_HelpTextPropertyId || id == UIA_FrameworkIdPropertyId) { v.vt=VT_BSTR; v.bstrVal=bstr(id == UIA_NamePropertyId ? n.get()->name : id == UIA_HelpTextPropertyId ? n.get()->description : u"Isoduo"); }
                else if (id == UIA_AcceleratorKeyPropertyId) { v.vt=VT_BSTR; v.bstrVal=bstr(n.get()->acceleratorKey); }
                else if (id == UIA_AccessKeyPropertyId) { v.vt=VT_BSTR; v.bstrVal=bstr(n.get()->accessKey); }
                else if (id == UIA_ControlTypePropertyId) { v.vt=VT_I4; v.lVal=controlType(n.get()->role); }
                else if (id == UIA_IsEnabledPropertyId || id == UIA_IsKeyboardFocusablePropertyId || id == UIA_HasKeyboardFocusPropertyId || id == UIA_IsOffscreenPropertyId || id == UIA_IsDataValidForFormPropertyId || id == UIA_IsControlElementPropertyId || id == UIA_IsContentElementPropertyId) {
                    v.vt=VT_BOOL; bool b = id == UIA_IsEnabledPropertyId ? ctx->effectiveEnabled(*n.get()) : id == UIA_IsKeyboardFocusablePropertyId ? n.get()->focusable : id == UIA_HasKeyboardFocusPropertyId ? n.get()->focused && ::GetFocus() == ctx->hwnd : id == UIA_IsOffscreenPropertyId ? !n.get()->bounds : id == UIA_IsDataValidForFormPropertyId ? !n.get()->invalid : true; v.boolVal=b ? VARIANT_TRUE : VARIANT_FALSE;
                }
                else if (id == UIA_LabeledByPropertyId && !n.get()->labelledBy.empty()) { v.vt=VT_UNKNOWN; v.punkVal=static_cast<IRawElementProviderSimple*>(ctx->provider(n.get()->labelledBy.front())); v.punkVal->AddRef(); }
                else if (id == UIA_DescribedByPropertyId && !n.get()->describedBy.empty()) {
                    auto array = SafeArrayCreateVector(VT_UNKNOWN, 0, static_cast<ULONG>(n.get()->describedBy.size()));
                    if (!array) return E_OUTOFMEMORY;
                    v.vt = VT_ARRAY | VT_UNKNOWN; v.parray = array;
                    for (LONG i = 0; i < static_cast<LONG>(n.get()->describedBy.size()); ++i) {
                        auto provider = static_cast<IRawElementProviderSimple*>(ctx->provider(n.get()->describedBy[i]));
                        auto inserted = SafeArrayPutElement(array, &i, provider);
                        if (FAILED(inserted)) return inserted;
                    }
                }
                return S_OK; }); Release();
            if (SUCCEEDED(hr)) *out = *result; else VariantClear(result.get()); return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr;
            if (!ctx->identityAvailable || (!valid && !disconnecting)) return UIA_E_ELEMENTNOTAVAILABLE;
            return root() ? UiaHostProviderFromHwnd(ctx->hwnd, out) : S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out=nullptr; auto result=std::make_shared<Provider*>(nullptr); AddRef();
            auto hr=ctx->call([this,direction,result] {
                const auto self = root() ? Query<NodeSnapshot>{} : readNode();
                if (!root() && !self) return statusHr(self.status);
                if (root() && (!valid || !ctx->alive)) return static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
                const auto parent = SemanticPanel(access(*ctx->ui)).semanticParent(ref);
                auto tree = ctx->ui->semantics();
                // UIA walks trees one sibling at a time. Read snapshots only until
                // the next exposed node is found, including offscreen options.
                auto findExposed = [&](auto first, auto last) {
                    for (; first != last; ++first) {
                        const auto node = first->id == ref.id
                            ? SemanticPanel::getExisting(*ctx->ui, *first, instance) : tree.get(*first);
                        if (node && !node.get()->hidden) {
                            *result = ctx->provider(*first, node.get()->instance);
                            return;
                        }
                    }
                };
                if (direction == NavigateDirection_Parent) {
                    if (!root()) *result = ctx->provider(parent, ref.item ? std::optional{instance} : std::nullopt);
                } else if (direction == NavigateDirection_FirstChild || direction == NavigateDirection_LastChild) {
                    auto children = tree.children(ref);
                    if (!children) return statusHr(children.status);
                    const auto& siblings = *children.get();
                    if (direction == NavigateDirection_FirstChild) findExposed(siblings.begin(), siblings.end());
                    else findExposed(siblings.rbegin(), siblings.rend());
                } else if (!root() && !self.get()->hidden) {
                    auto children = tree.children(parent);
                    if (!children) return statusHr(children.status);
                    const auto& siblings = *children.get();
                    auto current = std::find(siblings.begin(), siblings.end(), ref);
                    if (current != siblings.end()) {
                        if (direction == NavigateDirection_NextSibling) findExposed(std::next(current), siblings.end());
                        else if (direction == NavigateDirection_PreviousSibling)
                            findExposed(std::make_reverse_iterator(current), siblings.rend());
                    }
                }
                if (*result) (*result)->AddRef(); return S_OK; }); Release();
            if (SUCCEEDED(hr) && *result) *out=static_cast<IRawElementProviderFragment*>(*result); return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr;
            if ((!valid || !ctx->alive) && !disconnecting) return UIA_E_ELEMENTNOTAVAILABLE;
            if (!disconnecting) {
                AddRef(); auto hr = ctx->call([this] { return check(); }); Release();
                if (FAILED(hr)) return hr;
            }
            if (root()) return S_OK;
            auto a = SafeArrayCreateVector(VT_I4, 0, 2); if (!a) return E_OUTOFMEMORY;
            LONG i = 0; int prefix = UiaAppendRuntimeId; SafeArrayPutElement(a, &i, &prefix); i = 1; SafeArrayPutElement(a, &i, &serial); *out = a; return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER;
            *out = {};
            auto result = std::make_shared<UiaRect>();
            AddRef();
            auto hr = ctx->call([this, result] {
                if (root()) {
                    auto h = check();
                    if (FAILED(h)) return h;
                    RECT r{};
                    GetWindowRect(ctx->hwnd, &r);
                    *result = {double(r.left), double(r.top), double(r.right - r.left), double(r.bottom - r.top)};
                } else {
                    auto node = readNode();
                    if (!node) return statusHr(node.status);
                    if (node.get()->bounds) {
                        auto r = *node.get()->bounds;
                        POINT p{r.x, r.y};
                        ClientToScreen(ctx->hwnd, &p);
                        *result = {double(p.x), double(p.y), double(r.w), double(r.h)};
                    }
                }
                return S_OK;
            });
            Release();
            if (SUCCEEDED(hr)) *out = *result;
            return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        if (!out) return E_POINTER; *out = nullptr;
        AddRef(); auto hr = ctx->call([this] { return check(); }); Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { AddRef(); auto hr=ctx->call([this] { return statusHr(performExisting(Verb::focus).status); }); Release(); return hr; }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER;
            *out = nullptr;
            auto result = std::make_shared<Provider*>(nullptr);
            AddRef();
            auto hr = ctx->call([this, result] {
                auto h = check();
                if (FAILED(h)) return h;
                *result = ctx->provider({});
                (*result)->AddRef();
                return S_OK;
            });
            Release();
            if (SUCCEEDED(hr)) *out = static_cast<IRawElementProviderFragmentRoot*>(*result);
            return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr; auto result = std::make_shared<Provider*>(nullptr); AddRef();
            auto hr = ctx->call([this, x, y, result] {
                auto h = check(); if (FAILED(h)) return h;
                POINT point{static_cast<LONG>(x), static_cast<LONG>(y)}; ScreenToClient(ctx->hwnd, &point);
                auto visit = [&](auto&& self, const NodeRef& parent) -> void {
                    auto children = ctx->ui->semantics().children(parent); if (!children) return;
                    for (const auto& child : *children.get()) {
                        auto node = ctx->ui->semantics().get(child); if (!node || node.get()->hidden) continue;
                        if (node.get()->bounds && node.get()->bounds->contains(point.x, point.y)) *result = ctx->provider(child);
                        self(self, child);
                    }
                };
                visit(visit, {}); if (*result) (*result)->AddRef(); return S_OK;
            });
            Release(); if (SUCCEEDED(hr) && *result) *out = static_cast<IRawElementProviderFragment*>(*result); return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr; auto result = std::make_shared<Provider*>(nullptr); AddRef();
            auto hr = ctx->call([this, result] {
                auto h = check(); if (FAILED(h)) return h;
                if (::GetFocus() != ctx->hwnd) return S_OK;
                auto visit = [&](auto&& self, const NodeRef& parent) -> void {
                    auto children = ctx->ui->semantics().children(parent); if (!children) return;
                    for (const auto& child : *children.get()) {
                        auto node = ctx->ui->semantics().get(child); if (!node || node.get()->hidden) continue;
                        if (node.get()->focused) *result = ctx->provider(child);
                        self(self, child);
                    }
                };
                visit(visit, {}); if (*result) (*result)->AddRef(); return S_OK;
            });
            Release(); if (SUCCEEDED(hr) && *result) *out = static_cast<IRawElementProviderFragment*>(*result); return hr;
        });
    }
    HRESULT selectionGet(SAFEARRAY** out) noexcept {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr;
            auto result = std::make_shared<SAFEARRAY*>(nullptr); AddRef();
            auto hr = ctx->call([this, result] {
                auto h = check(); if (FAILED(h)) return h;
                auto children = ctx->ui->semantics().children(ref); if (!children) return statusHr(children.status);
                std::vector<IRawElementProviderSimple*> selected;
                for (auto& child : *children.get()) { auto n = ctx->ui->semantics().get(child); if (n && n.get()->selected) selected.push_back(static_cast<IRawElementProviderSimple*>(ctx->provider(child, n.get()->instance))); }
                auto a = SafeArrayCreateVector(VT_UNKNOWN, 0, static_cast<ULONG>(selected.size())); if (!a) return E_OUTOFMEMORY;
                for (LONG i = 0; i < static_cast<LONG>(selected.size()); ++i) SafeArrayPutElement(a, &i, selected[i]);
                *result = a; return S_OK;
            }); Release(); if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT selectionCanSelectMultiple(BOOL* out) { if (!out) return E_POINTER; *out = FALSE; AddRef(); auto hr = ctx->call([this] { return check(); }); Release(); return hr; }
    HRESULT selectionIsRequired(BOOL* out) noexcept {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; auto result = std::make_shared<BOOL>(FALSE); AddRef();
            auto hr = ctx->call([this, result] { auto node = readNode(); if (!node) return statusHr(node.status); *result = node.get()->selectionRequired; return S_OK; });
            Release(); if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE Select() override { return perform(Verb::select); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return perform(Verb::select); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; auto result = std::make_shared<BOOL>(FALSE); AddRef();
            auto hr = ctx->call([this, result] { auto node = readNode(); if (!node) return statusHr(node.status); *result = node.get()->selected; return S_OK; });
            Release(); if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr; auto result = std::make_shared<Provider*>(nullptr); AddRef();
            auto hr = ctx->call([this, result] { auto h = check(); if (FAILED(h)) return h; *result = ctx->provider({ref.id}, instance); (*result)->AddRef(); return S_OK; });
            Release(); if (SUCCEEDED(hr)) *out = static_cast<IRawElementProviderSimple*>(*result); return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE Expand() override { return perform(Verb::open); }
    HRESULT STDMETHODCALLTYPE Collapse() override { return perform(Verb::cancel); }
    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(ExpandCollapseState* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; auto result = std::make_shared<ExpandCollapseState>(ExpandCollapseState_Collapsed); AddRef();
            auto hr = ctx->call([this, result] { auto node = readNode(); if (!node) return statusHr(node.status); *result = node.get()->expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed; return S_OK; });
            Release(); if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE SetValue(double value) override {
        if (!std::isfinite(value) || std::trunc(value) != value || value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) return E_INVALIDARG;
        AddRef(); auto hr = ctx->call([this, value] { return statusHr(performExisting(Verb::setValue, static_cast<int>(value)).status); }); Release(); return hr;
    }
    HRESULT rangeProperty(double* out, int which) noexcept {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; auto result = std::make_shared<double>(0); AddRef();
            auto hr = ctx->call([this, result, which] { auto n = readNode(); if (!n) return statusHr(n.status);
                auto r = n.get()->range.value_or(SliderRange{0, 100, 1});
                *result = which == 0 ? n.get()->numericValue.value_or(0) : which == 1 ? r.minimum : which == 2 ? r.maximum : r.step; return S_OK; });
            Release(); if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* out) override { return rangeProperty(out, 0); }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* out) override { return rangeProperty(out, 1); }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* out) override { return rangeProperty(out, 2); }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* out) override { return rangeProperty(out, 3); }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* out) override { return rangeProperty(out, 3); }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; auto result = std::make_shared<BOOL>(FALSE); AddRef();
            auto hr = ctx->call([this, result] { auto n = readNode(); if (!n) return statusHr(n.status); *result = n.get()->readOnly || n.get()->role == Role::progress; return S_OK; });
            Release(); if (SUCCEEDED(hr)) *out = *result; return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE Close() override { return perform(Verb::cancel); }
    HRESULT STDMETHODCALLTYPE SetVisualState(WindowVisualState) override { return UIA_E_INVALIDOPERATION; }
    HRESULT STDMETHODCALLTYPE WaitForInputIdle(int, BOOL* out) override { if (!out) return E_POINTER; *out = TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_CanMaximize(BOOL* out) override { if (!out) return E_POINTER; *out = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_CanMinimize(BOOL* out) override { if (!out) return E_POINTER; *out = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsModal(BOOL* out) override { if (!out) return E_POINTER; *out = TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsTopmost(BOOL* out) override { if (!out) return E_POINTER; *out = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_WindowVisualState(WindowVisualState* out) override { if (!out) return E_POINTER; *out = WindowVisualState_Normal; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_WindowInteractionState(WindowInteractionState* out) override { if (!out) return E_POINTER; *out = WindowInteractionState_Running; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY**) override;
    HRESULT STDMETHODCALLTYPE GetVisibleRanges(SAFEARRAY**) override;
    HRESULT STDMETHODCALLTYPE RangeFromChild(IRawElementProviderSimple*, ITextRangeProvider**) override;
    HRESULT STDMETHODCALLTYPE RangeFromPoint(UiaPoint, ITextRangeProvider**) override;
    HRESULT STDMETHODCALLTYPE get_DocumentRange(ITextRangeProvider**) override;
    HRESULT STDMETHODCALLTYPE get_SupportedTextSelection(SupportedTextSelection* out) override {
        if (!out) return E_POINTER; *out = SupportedTextSelection_None;
        AddRef(); auto hr = ctx->call([this] { return check(); }); Release();
        if (SUCCEEDED(hr)) *out = SupportedTextSelection_Single; return hr;
    }
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!value) return E_INVALIDARG;
            std::u16string copy(reinterpret_cast<const char16_t*>(value));
            AddRef(); auto hr = ctx->call([this, copy = std::move(copy)] {
                auto h = check(); if (FAILED(h)) return h;
                if (ctx->hooks && ctx->hooks->internalErrorOnce == RendererTestHooks::InternalErrorSite::uiaProvider) {
                    ctx->hooks->internalErrorOnce.reset();
                    throw std::runtime_error("Injected UIA provider failure");
                }
                return statusHr(performExisting(Verb::setValue, copy).status);
            }); Release(); return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER; *out = nullptr;
            auto result = std::make_shared<std::u16string>(); AddRef();
            auto hr = ctx->call([this, result] { auto n = readNode(); if (!n) return statusHr(n.status); *result = n.get()->value; return S_OK; }); Release();
            if (SUCCEEDED(hr)) { *out = bstr(*result); if (!*out) return E_OUTOFMEMORY; } return hr;
        });
    }
    // A multi-line text field scrolls vertically, by display lines: small steps are one line, large ones a page.
    template<class Action>
    HRESULT scrollCall(Action action) noexcept {
        AddRef();
        auto hr = ctx->call([this, action = std::move(action)] {
            auto n = readNode(); if (!n) return statusHr(n.status);
            if (!n || !n.get()->scroll) return static_cast<HRESULT>(UIA_E_NOTSUPPORTED);
            return action(*n.get()->scroll);
        });
        Release(); return hr;
    }
    static unsigned mostFirst(const TextFieldScroll& s) { return s.lineCount > s.visibleLines ? s.lineCount - s.visibleLines : 0; }
    HRESULT STDMETHODCALLTYPE Scroll(ScrollAmount horizontal, ScrollAmount vertical) override {
        if (horizontal != ScrollAmount_NoAmount) return UIA_E_INVALIDOPERATION;
        return scrollCall([&](const TextFieldScroll& s) {
            long long step = vertical == ScrollAmount_SmallIncrement ? 1 : vertical == ScrollAmount_SmallDecrement ? -1
                : vertical == ScrollAmount_LargeIncrement ? static_cast<long long>(s.visibleLines) : vertical == ScrollAmount_LargeDecrement ? -static_cast<long long>(s.visibleLines) : 0;
            auto target = std::clamp(static_cast<long long>(s.firstLine) + step, 0LL, static_cast<long long>(mostFirst(s)));
            if (target == s.firstLine) return S_OK;
            return statusHr(performExisting(Verb::scroll, static_cast<int>(target)).status);
        });
    }
    HRESULT STDMETHODCALLTYPE SetScrollPercent(double horizontal, double vertical) override {
        if (horizontal != -1.0) return UIA_E_INVALIDOPERATION;
        if (vertical == -1.0) return S_OK;
        if (!(vertical >= 0 && vertical <= 100)) return E_INVALIDARG;
        return scrollCall([&](const TextFieldScroll& s) {
            auto target = static_cast<int>(std::lround(vertical / 100.0 * mostFirst(s)));
            return statusHr(performExisting(Verb::scroll, target).status);
        });
    }
    template<class Value>
    HRESULT scrollValue(Value value, double* out) noexcept {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER;
            *out = 0;
            auto result = std::make_shared<double>(0);
            auto hr = scrollCall([&](const TextFieldScroll& s) { *result = value(s); return S_OK; });
            if (SUCCEEDED(hr)) *out = *result;
            return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE get_HorizontalScrollPercent(double* out) override { return scrollValue([](const TextFieldScroll&) { return static_cast<double>(-1.0); }, out); }
    HRESULT STDMETHODCALLTYPE get_VerticalScrollPercent(double* out) override {
        return scrollValue([](const TextFieldScroll& s) { return mostFirst(s) ? 100.0 * s.firstLine / mostFirst(s) : 0.0; }, out);
    }
    HRESULT STDMETHODCALLTYPE get_HorizontalViewSize(double* out) override { return scrollValue([](const TextFieldScroll&) { return 100.0; }, out); }
    HRESULT STDMETHODCALLTYPE get_VerticalViewSize(double* out) override {
        return scrollValue([](const TextFieldScroll& s) { return s.lineCount > s.visibleLines ? 100.0 * s.visibleLines / s.lineCount : 100.0; }, out);
    }
    template<class Value>
    HRESULT scrollFlag(Value value, BOOL* out) noexcept {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER;
            *out = FALSE;
            auto result = std::make_shared<bool>(false);
            auto hr = scrollCall([&](const TextFieldScroll& s) { *result = value(s); return S_OK; });
            if (SUCCEEDED(hr)) *out = *result ? TRUE : FALSE;
            return hr;
        });
    }
    HRESULT STDMETHODCALLTYPE get_HorizontallyScrollable(BOOL* out) override { return scrollFlag([](const TextFieldScroll&) { return false; }, out); }
    HRESULT STDMETHODCALLTYPE get_VerticallyScrollable(BOOL* out) override { return scrollFlag([](const TextFieldScroll& s) { return s.lineCount > s.visibleLines; }, out); }
    HRESULT STDMETHODCALLTYPE Invoke() override { return perform(Verb::invoke); }
    HRESULT STDMETHODCALLTYPE Toggle() override { return perform(Verb::toggle); }
    HRESULT perform(Verb v) { AddRef(); auto hr=ctx->call([this,v] { return statusHr(performExisting(v).status); }); Release(); return hr; }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* out) noexcept override {
        return ctx->invokeProvider([&]() -> HRESULT {
            if (!out) return E_POINTER;
            auto result = std::make_shared<ToggleState>(ToggleState_Off);
            AddRef();
            auto hr = ctx->call([this, result] {
                auto node = readNode();
                if (!node) return statusHr(node.status);
                *result = node.get()->checked.value_or(false) ? ToggleState_On : ToggleState_Off;
                return S_OK;
            });
            Release();
            if (SUCCEEDED(hr)) *out = *result;
            return hr;
        });
    }
};


// ITextProvider and ISelectionProvider both declare GetSelection with different
// meanings. A tear-off keeps their COM identities and results distinct.
class SelectionProvider final : public ISelectionProvider {
    std::atomic<ULONG> refs_{1}; Provider* owner_;
public:
    explicit SelectionProvider(Provider* owner) : owner_(owner) { owner_->AddRef(); }
    ~SelectionProvider() { owner_->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER; *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(ISelectionProvider)) return E_NOINTERFACE;
        *out = static_cast<ISelectionProvider*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { auto n = --refs_; if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY** out) override { return owner_->selectionGet(out); }
    HRESULT STDMETHODCALLTYPE get_CanSelectMultiple(BOOL* out) override { return owner_->selectionCanSelectMultiple(out); }
    HRESULT STDMETHODCALLTYPE get_IsSelectionRequired(BOOL* out) override { return owner_->selectionIsRequired(out); }
};
IUnknown* makeSelectionProvider(Provider* owner) { return static_cast<ISelectionProvider*>(new SelectionProvider(owner)); }

class TextRange final : public ITextRangeProvider {
    std::atomic<ULONG> refs_{1};
    Provider *owner_;
    unsigned first_, last_;
    std::u16string version_;
    std::uint64_t revision_;
    template<class Action>
    HRESULT call(Action action) noexcept {
        AddRef();
        auto hr = owner_->ctx->call([this, action = std::move(action)] {
            auto n = owner_->readNode();
            if (!n || n.get()->textRevision != revision_)
                return static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
            return action(*n.get());
        });
        Release();
        return hr;
    }
    const Placement *placement() const {
        return findPlacement(owner_->ctx->frame(), owner_->ref.id);
    }
    // Boundaries in committed-text offsets from offsets of the visible text (composition included).
    std::vector<unsigned> committed(const std::vector<unsigned> &visible) const {
        std::vector<unsigned> out;
        auto session = SemanticPanel(access(*owner_->ctx->ui)).edit(owner_->ref.id);
        for (auto offset : visible) {
            if (session && session->composing && offset > session->begin()) {
                auto end = session->begin() + static_cast<unsigned>(session->preedit.size());
                if (offset < end)
                    continue;
                offset = offset - static_cast<unsigned>(session->preedit.size()) + session->end() -
                         session->begin();
            }
            if (offset <= version_.size() && (out.empty() || out.back() != offset))
                out.push_back(offset);
        }
        if (out.empty() || out.front() != 0)
            out.insert(out.begin(), 0);
        if (out.back() != version_.size())
            out.push_back(static_cast<unsigned>(version_.size()));
        return out;
    }
    std::vector<unsigned> stops() const {
        std::vector<unsigned> raw;
        if (auto p = placement()) {
            if (p->multiline) {
                for (const auto &line : p->view.lines)
                    for (const auto &stop : line.run.stops)
                        raw.push_back(line.begin + stop.first);
            } else
                for (const auto &stop : p->run.stops)
                    raw.push_back(stop.first);
        }
        return committed(raw);
    }
    // Words and paragraphs come from the text itself, with the same boundaries a double or triple click uses
    // (#83); lines are real units only in a multi-line field (they depend on wrapping); every other unit is the
    // whole document, as before.
    bool granular(TextUnit unit) const {
        if (unit == TextUnit_Character || unit == TextUnit_Word || unit == TextUnit_Paragraph)
            return true;
        auto p = placement();
        return p && p->multiline && unit == TextUnit_Line;
    }
    std::vector<unsigned> boundaries(TextUnit unit) const {
        if (unit == TextUnit_Character)
            return stops();
        if (unit == TextUnit_Word || unit == TextUnit_Paragraph) {
            auto out = unit == TextUnit_Word ? SemanticPanel(access(*owner_->ctx->ui)).wordUnitBoundaries(owner_->ref.id)
                                             : SemanticPanel(access(*owner_->ctx->ui)).paragraphBoundaries(owner_->ref.id);
            if (out.empty() || out.back() != version_.size())
                out.push_back(static_cast<unsigned>(version_.size()));
            return out;
        }
        std::vector<unsigned> raw;
        if (auto p = placement(); p && p->multiline && unit == TextUnit_Line)
            for (std::size_t i = 0; i < p->view.lines.size(); ++i)
                raw.push_back(p->view.lines[i].begin);
        auto out = committed(raw);
        if (raw.empty())
            out = {0, static_cast<unsigned>(version_.size())};
        return out;
    }
    static bool endpoint(TextPatternRangeEndpoint e) {
        return e == TextPatternRangeEndpoint_Start || e == TextPatternRangeEndpoint_End;
    }

  public:
    TextRange(Provider *p, unsigned a, unsigned b, std::u16string v, std::uint64_t revision)
        : owner_(p), first_(a), last_(b), version_(std::move(v)),
          revision_(revision) {
        owner_->AddRef();
    }
    ~TextRange() {
        owner_->Release();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id != __uuidof(IUnknown) && id != __uuidof(ITextRangeProvider))
            return E_NOINTERFACE;
        *out = static_cast<ITextRangeProvider *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        auto n = --refs_;
        if (!n)
            delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Clone(ITextRangeProvider **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return call([&](const auto &) {
            *out = new TextRange(owner_, first_, last_, version_, revision_);
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE Compare(ITextRangeProvider *r, BOOL *out) override {
        if (!out)
            return E_POINTER;
        *out = FALSE;
        auto o = dynamic_cast<TextRange *>(r);
        if (!o || o->owner_ != owner_)
            return E_INVALIDARG;
        return call([&](const auto &) {
            if (o->revision_ != revision_)
                return static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
            *out = first_ == o->first_ && last_ == o->last_;
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE CompareEndpoints(TextPatternRangeEndpoint e, ITextRangeProvider *r,
                                               TextPatternRangeEndpoint f, int *out) override {
        if (!out)
            return E_POINTER;
        *out = 0;
        auto o = dynamic_cast<TextRange *>(r);
        if (!o || o->owner_ != owner_ || !endpoint(e) || !endpoint(f))
            return E_INVALIDARG;
        return call([&](const auto &) {
            if (o->revision_ != revision_)
                return static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
            auto a = e == TextPatternRangeEndpoint_Start ? first_ : last_,
                 b = f == TextPatternRangeEndpoint_Start ? o->first_ : o->last_;
            *out = a < b ? -1 : a > b ? 1 : 0;
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE ExpandToEnclosingUnit(TextUnit unit) override {
        if (unit < TextUnit_Character || unit > TextUnit_Document)
            return E_INVALIDARG;
        return call([&](const auto &) {
            if (!granular(unit)) {
                first_ = 0;
                last_ = static_cast<unsigned>(version_.size());
            } else {
                auto v = boundaries(unit);
                auto it = std::upper_bound(v.begin(), v.end(), first_);
                if (it == v.end()) {
                    last_ = v.back();
                    first_ = v.size() > 1 ? v[v.size() - 2] : last_;
                } else {
                    last_ = *it;
                    first_ = it == v.begin() ? 0 : *std::prev(it);
                }
            }
            return S_OK;
        });
    }
    // Rich text attributes. The style of the text decides weight, slant, underline and the foreground color the
    // field draws with right now (the color name resolved for the current theme).
    static bool richAttribute(TEXTATTRIBUTEID id) {
        return id == UIA_FontWeightAttributeId || id == UIA_IsItalicAttributeId || id == UIA_UnderlineStyleAttributeId ||
               id == UIA_ForegroundColorAttributeId;
    }
    std::optional<long> attributeKey(TEXTATTRIBUTEID id, const TextStyle &style) const {
        switch (id) {
        case UIA_FontWeightAttributeId: return style.bold ? 700 : 400;
        case UIA_IsItalicAttributeId: return style.italic ? 1 : 0;
        case UIA_UnderlineStyleAttributeId: return style.underline ? 1 : 0;  // TextDecorationLineStyle_Single
        case UIA_ForegroundColorAttributeId: {
            auto color = owner_->ctx->ui->semantics().textColor(owner_->ref, style.color);
            if (!color) return std::nullopt;
            return static_cast<long>(color.get()->r | (color.get()->g << 8) | (color.get()->b << 16));  // COLORREF
        }
        default: return std::nullopt;
        }
    }
    // The range cut wherever the style changes, each piece with the attribute's value. An empty range is one
    // piece: the style of the character at the caret (the last one at the end of the text).
    std::vector<std::tuple<unsigned, unsigned, long>> attributeRuns(const NodeSnapshot &n, TEXTATTRIBUTEID id) const {
        std::vector<std::tuple<unsigned, unsigned, long>> runs;
        std::vector<unsigned> cuts{first_, last_};
        if (first_ == last_) {
            const unsigned at = first_ < version_.size() || first_ == 0 ? first_ : first_ - 1;
            if (auto key = attributeKey(id, styleAt(n.styles, at))) runs.emplace_back(first_, last_, *key);
            return runs;
        }
        for (const auto &span : n.styles)
            for (unsigned edge : {span.start, span.start + span.length})
                if (edge > first_ && edge < last_) cuts.push_back(edge);
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
            auto key = attributeKey(id, styleAt(n.styles, cuts[i]));
            if (!key) return {};
            if (!runs.empty() && std::get<2>(runs.back()) == *key) std::get<1>(runs.back()) = cuts[i + 1];
            else runs.emplace_back(cuts[i], cuts[i + 1], *key);
        }
        return runs;
    }
    HRESULT STDMETHODCALLTYPE FindAttribute(TEXTATTRIBUTEID id, VARIANT value, BOOL backward,
                                            ITextRangeProvider **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return call([&](const NodeSnapshot &n) {
            if (!n.rich || !richAttribute(id))
                return static_cast<HRESULT>(UIA_E_NOTSUPPORTED);
            long wanted = 0;
            if (id == UIA_IsItalicAttributeId) {
                if (value.vt != VT_BOOL) return static_cast<HRESULT>(E_INVALIDARG);
                wanted = value.boolVal != VARIANT_FALSE ? 1 : 0;
            } else {
                if (value.vt != VT_I4) return static_cast<HRESULT>(E_INVALIDARG);
                wanted = value.lVal;
            }
            auto runs = attributeRuns(n, id);
            if (backward) std::reverse(runs.begin(), runs.end());
            for (const auto &[a, b, key] : runs)
                if (key == wanted) {
                    *out = new TextRange(owner_, a, b, version_, revision_);
                    break;
                }
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE FindText(BSTR text, BOOL backward, BOOL ignore,
                                       ITextRangeProvider **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        const auto len = SysStringLen(text);
        if (!len)
            return E_INVALIDARG;
        return call([&](const auto &) {
            if (len <= last_ - first_)
                for (unsigned i = 0; i <= last_ - first_ - len; ++i) {
                    auto at = backward ? last_ - static_cast<unsigned>(len) - i : first_ + i;
                    if (CompareStringOrdinal(reinterpret_cast<const wchar_t *>(version_.data() + at),
                                             static_cast<int>(len), text, static_cast<int>(len),
                                             ignore) == CSTR_EQUAL) {
                        *out = new TextRange(owner_, at, at + static_cast<unsigned>(len), version_, revision_);
                        break;
                    }
                }
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE GetAttributeValue(TEXTATTRIBUTEID id, VARIANT *out) override {
        if (!out)
            return E_POINTER;
        VariantInit(out);
        return call([&](const auto &n) {
            if (id == UIA_IsReadOnlyAttributeId) {
                out->vt = VT_BOOL;
                out->boolVal = n.readOnly ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            }
            if (id == UIA_HorizontalTextAlignmentAttributeId) {  // #80: the field's own alignment, one value for the whole range
                out->vt = VT_I4;
                // #84: justify and distribute are both Justified (UIA has no distributed value); while the user's
                // "justified text as left" setting is on, what is drawn (and so reported) is Left.
                // Reachability (code review 2026-11-12, item 12): only text fields expose a TextPattern and a text
                // field refuses `distribute`, while labels (the only components that can be distributed) have no
                // TextPattern. So `distribute` never reaches this line today; the branch stays so that a label
                // TextPattern (should one ever be added) already reports it, and the "distribute reports Justified"
                // line of the #84 spec contradicts #82 item 7 (labels are not text ranges) until then.
                switch (detail::drawnTextAlign(n.textAlign, owner_->ctx->ui->presentation())) {
                case TextAlign::justify: case TextAlign::distribute: out->lVal = HorizontalTextAlignment_Justified; break;
                case TextAlign::center: out->lVal = HorizontalTextAlignment_Centered; break;
                case TextAlign::right: out->lVal = HorizontalTextAlignment_Right; break;
                default: out->lVal = HorizontalTextAlignment_Left; break;
                }
                return S_OK;
            }
            if (id == UIA_LineSpacingAttributeId) {  // #80: a VT_BSTR; the multiple of the font's line height, e.g. "1.4" ("1" is single spacing)
                char digits[32];
                std::snprintf(digits, sizeof digits, "%.2f", n.lineSpacing);
                std::string text = digits;
                while (text.back() == '0') text.pop_back();
                if (text.back() == '.') text.pop_back();
                out->bstrVal = SysAllocString(std::wstring(text.begin(), text.end()).c_str());
                out->vt = VT_BSTR;
                return out->bstrVal ? S_OK : E_OUTOFMEMORY;
            }
            if (n.rich && richAttribute(id)) {
                auto runs = attributeRuns(n, id);
                if (!runs.empty()) {
                    const long key = std::get<2>(runs.front());
                    const bool mixed = std::any_of(runs.begin(), runs.end(), [&](const auto &run) { return std::get<2>(run) != key; });
                    if (mixed) {  // the range holds more than one value
                        out->vt = VT_UNKNOWN;
                        return UiaGetReservedMixedAttributeValue(&out->punkVal);
                    }
                    if (id == UIA_IsItalicAttributeId) {
                        out->vt = VT_BOOL;
                        out->boolVal = key ? VARIANT_TRUE : VARIANT_FALSE;
                    } else {
                        out->vt = VT_I4;
                        out->lVal = key;
                    }
                    return S_OK;
                }
            }
            out->vt = VT_UNKNOWN;
            return UiaGetReservedNotSupportedValue(&out->punkVal);
        });
    }
    HRESULT STDMETHODCALLTYPE GetBoundingRectangles(SAFEARRAY **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return call([&](const auto &) {
            std::vector<Rect> rectangles;
            if (auto p = placement(); p && first_ != last_) {
                auto editor = p->textField.editor;
                editor.x += p->bounds.x; editor.y += p->bounds.y;
                auto clip = intersect(editor, p->clip);
                auto add = [&](unsigned a, unsigned b) {
                    if (p->multiline) {  // one rectangle per visible line the range touches
                        const auto &v = p->view;
                        const auto endLine = static_cast<unsigned>(std::min<std::size_t>(v.first + v.visible, v.lines.size()));
                        for (unsigned i = v.first; i < endLine; ++i) {
                            const auto &line = v.lines[i];
                            auto from = std::max(a, line.begin), to = std::min(b, line.end);
                            if (from > to || (from == to && !(a == b))) continue;
                            if (from == to && line.end > line.begin) continue;
                            int y = v.rowY(i);
                            int left = v.text.x + static_cast<int>(std::lround(v.xInLine(i, from))), right = v.text.x + static_cast<int>(std::lround(v.xInLine(i, to)));
                            auto r = intersect({left, y, std::max(0, right - left), v.rowHeight}, clip);
                            if (r.w > 0 && r.h > 0) rectangles.push_back(r);
                        }
                        return;
                    }
                    int left = p->caretX(a), right = p->caretX(b);
                    auto r = intersect({left, editor.y, std::max(0, right-left), editor.h}, clip);
                    if (r.w > 0 && r.h > 0) rectangles.push_back(r);
                };
                auto session = SemanticPanel(access(*owner_->ctx->ui)).edit(owner_->ref.id);
                if (session && session->composing) {
                    auto begin = session->begin(), end = session->end();
                    if (first_ < begin) add(first_, std::min(last_, begin));
                    if (last_ > end) {
                        auto offset = static_cast<unsigned>(session->preedit.size());
                        add(std::max(first_, end) - end + begin + offset, last_ - end + begin + offset);
                    }
                } else add(first_, last_);
            }
            *out = SafeArrayCreateVector(VT_R8, 0, static_cast<ULONG>(rectangles.size() * 4));
            if (!*out) return E_OUTOFMEMORY;
            LONG i = 0;
            for (auto r : rectangles) {
                POINT pt{r.x, r.y}; ClientToScreen(owner_->ctx->hwnd, &pt);
                double values[] = {double(pt.x), double(pt.y), double(r.w), double(r.h)};
                for (double value : values) { SafeArrayPutElement(*out, &i, &value); ++i; }
            }
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE GetEnclosingElement(IRawElementProviderSimple **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return call([&](const auto &) {
            *out = static_cast<IRawElementProviderSimple *>(owner_);
            owner_->AddRef();
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE GetText(int max, BSTR *out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (max < -1)
            return E_INVALIDARG;
        return call([&](const auto &) {
            auto n = last_ - first_;
            if (max >= 0)
                n = std::min(n, static_cast<unsigned>(max));
            *out = bstr(std::u16string_view(version_).substr(first_, n));
            return *out ? S_OK : E_OUTOFMEMORY;
        });
    }
    HRESULT STDMETHODCALLTYPE MoveEndpointByUnit(TextPatternRangeEndpoint e, TextUnit unit, int count,
                                                 int *moved) override {
        if (!moved)
            return E_POINTER;
        *moved = 0;
        if (!endpoint(e) || unit < TextUnit_Character || unit > TextUnit_Document)
            return E_INVALIDARG;
        return call([&](const auto &) {
            auto v = granular(unit)
                         ? boundaries(unit)
                         : std::vector<unsigned>{0, static_cast<unsigned>(version_.size())};
            unsigned pos = e == TextPatternRangeEndpoint_Start ? first_ : last_;
            auto i = static_cast<long long>(std::lower_bound(v.begin(), v.end(), pos) - v.begin());
            i = std::min(i, static_cast<long long>(v.size() - 1));
            auto j = std::clamp(i + count, 0LL, static_cast<long long>(v.size() - 1));
            *moved = static_cast<int>(j - i);
            pos = v[static_cast<size_t>(j)];
            if (e == TextPatternRangeEndpoint_Start) {
                first_ = pos;
                last_ = std::max(last_, first_);
            } else {
                last_ = pos;
                first_ = std::min(first_, last_);
            }
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE Move(TextUnit unit, int count, int *moved) override {
        if (!moved)
            return E_POINTER;
        *moved = 0;
        if (unit < TextUnit_Character || unit > TextUnit_Document)
            return E_INVALIDARG;
        return call([&](const auto &) {
            if (!count)
                return S_OK;
            if (!granular(unit)) {
                first_ = 0;
                last_ = static_cast<unsigned>(version_.size());
                return S_OK;
            }
            auto v = boundaries(unit);
            bool empty = first_ == last_;
            auto it = std::upper_bound(v.begin(), v.end(), first_);
            long long i = it == v.begin() ? 0 : it - v.begin() - 1;
            long long max = std::max(0LL, static_cast<long long>(v.size()) - (empty ? 1 : 2));
            i = std::min(i, max);
            auto j = std::clamp(i + count, 0LL, max);
            first_ = v[static_cast<size_t>(j)];
            last_ = empty ? first_ : v[static_cast<size_t>(j + 1)];
            *moved = static_cast<int>(j - i);
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE MoveEndpointByRange(TextPatternRangeEndpoint e, ITextRangeProvider *r,
                                                  TextPatternRangeEndpoint f) override {
        auto o = dynamic_cast<TextRange *>(r);
        if (!o || o->owner_ != owner_ || !endpoint(e) || !endpoint(f))
            return E_INVALIDARG;
        return call([&](const auto &) {
            if (revision_ != o->revision_)
                return static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE);
            unsigned pos = f == TextPatternRangeEndpoint_Start ? o->first_ : o->last_;
            if (e == TextPatternRangeEndpoint_Start) {
                first_ = pos;
                last_ = std::max(last_, first_);
            } else {
                last_ = pos;
                first_ = std::min(first_, last_);
            }
            return S_OK;
        });
    }
    HRESULT STDMETHODCALLTYPE Select() override {
        return call([&](const auto &) {
            return statusHr(
                owner_->performExisting(Verb::select, Selection{first_, last_}).status);
        });
    }
    HRESULT STDMETHODCALLTYPE AddToSelection() override {
        return call([&](const auto &n) {
            auto s = n.textSelection.value_or(Selection{});
            if (s.anchor != s.caret &&
                (std::min(s.anchor, s.caret) != first_ || std::max(s.anchor, s.caret) != last_))
                return static_cast<HRESULT>(UIA_E_INVALIDOPERATION);
            return statusHr(
                owner_->performExisting(Verb::select, Selection{first_, last_}).status);
        });
    }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override {
        return call([](const auto &) { return static_cast<HRESULT>(UIA_E_INVALIDOPERATION); });
    }
    HRESULT STDMETHODCALLTYPE ScrollIntoView(BOOL alignToTop) override {
        return call([&](const auto &n) {
            auto p = placement();
            if (!p || !p->multiline || !n.scroll)
                return static_cast<HRESULT>(UIA_E_NOTSUPPORTED);
            // Offsets here are committed text; the lines are laid out over the visible text.
            auto session = SemanticPanel(access(*owner_->ctx->ui)).edit(owner_->ref.id);
            unsigned at = first_;
            if (session && session->composing && at > session->begin())
                at += static_cast<unsigned>(session->preedit.size()) - (session->end() - session->begin());
            auto view = p->view;
            view.upstream = false;
            long long line = view.lineOf(at), visible = n.scroll->visibleLines;
            long long target = alignToTop ? line : line - visible + 1;
            long long most = n.scroll->lineCount > n.scroll->visibleLines ? n.scroll->lineCount - n.scroll->visibleLines : 0;
            if (line >= n.scroll->firstLine && line < n.scroll->firstLine + visible)
                return S_OK;
            return statusHr(owner_->performExisting(Verb::scroll, static_cast<int>(std::clamp(target, 0LL, most))).status);
        });
    }
    HRESULT STDMETHODCALLTYPE GetChildren(SAFEARRAY **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return call([&](const auto &) {
            *out = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);
            return *out ? S_OK : E_OUTOFMEMORY;
        });
    }
};
static HRESULT ranges(ITextRangeProvider *range, SAFEARRAY **out) {
    *out = SafeArrayCreateVector(VT_UNKNOWN, 0, range ? 1 : 0);
    if (!*out) {
        if (range)
            range->Release();
        return E_OUTOFMEMORY;
    }
    if (range) {
        LONG i = 0;
        auto h = SafeArrayPutElement(*out, &i, range);
        range->Release();
        return h;
    }
    return S_OK;
}
HRESULT Provider::get_DocumentRange(ITextRangeProvider **out) {
    if (!out)
        return E_POINTER;
    *out = nullptr;
    AddRef();
    auto h = ctx->call([&] {
        auto n = readNode();
        if (!n) return statusHr(n.status);
        *out = new TextRange(this, 0, static_cast<unsigned>(n.get()->value.size()), n.get()->value, n.get()->textRevision);
        return S_OK;
    });
    Release();
    return h;
}
HRESULT Provider::GetSelection(SAFEARRAY **out) {
    if (!out)
        return E_POINTER;
    *out = nullptr;
    AddRef();
    auto h = ctx->call([&] {
        auto n = readNode();
        if (!n) return statusHr(n.status);
        auto s = n.get()->textSelection.value_or(Selection{});
        return ranges(new TextRange(this, std::min(s.anchor, s.caret), std::max(s.anchor, s.caret), n.get()->value, n.get()->textRevision),
                      out);
    });
    Release();
    return h;
}
HRESULT Provider::GetVisibleRanges(SAFEARRAY **out) {
    if (!out)
        return E_POINTER;
    *out = nullptr;
    AddRef();
    auto h = ctx->call([&] {
        auto n = readNode();
        if (!n) return statusHr(n.status);
        const auto& frame = ctx->frame();
        auto p = findPlacement(frame, ref.id);
        if (!p || n.get()->hidden) return ranges(nullptr, out);
        auto editor = p->textField.editor; editor.x += p->bounds.x; editor.y += p->bounds.y;
        auto clip = intersect(editor, p->clip);
        if (clip.w <= 0 || clip.h <= 0) return ranges(nullptr, out);
        auto first = placementTextOffset(frame, ref.id, clip.x);
        auto last = placementTextOffset(frame, ref.id, clip.x + clip.w);
        if (p->multiline) {  // the lines in view, from the start of the first to the end of the last
            const auto& v = p->view;
            const auto endLine = std::min<std::size_t>(v.first + v.visible, v.lines.size());
            first = v.lines[v.first].begin; last = v.lines[endLine - 1].end;
        }
        auto session = SemanticPanel(access(*ctx->ui)).edit(ref.id);
        auto committed = [&](unsigned pos) {
            if (session && session->composing && pos > session->begin()) {
                auto end = session->begin() + static_cast<unsigned>(session->preedit.size());
                pos = pos < end ? session->begin() : pos - static_cast<unsigned>(session->preedit.size()) + session->end() - session->begin();
            }
            return std::min(pos, static_cast<unsigned>(n.get()->value.size()));
        };
        first = committed(first); last = committed(last);
        return ranges(new TextRange(this, std::min(first,last), std::max(first,last), n.get()->value, n.get()->textRevision), out);
    });
    Release();
    return h;
}
HRESULT Provider::RangeFromChild(IRawElementProviderSimple *, ITextRangeProvider **out) {
    if (!out)
        return E_POINTER;
    *out = nullptr;
    AddRef(); auto hr = ctx->call([this] { return check(); }); Release();
    return FAILED(hr) ? hr : E_INVALIDARG;
}
HRESULT Provider::RangeFromPoint(UiaPoint point, ITextRangeProvider **out) {
    if (!out)
        return E_POINTER;
    *out = nullptr;
    AddRef();
    auto h = ctx->call([&] {
        auto n = readNode();
        if (!n) return statusHr(n.status);
        POINT p{static_cast<LONG>(point.x), static_cast<LONG>(point.y)};
        ScreenToClient(ctx->hwnd, &p);
        unsigned offset = placementTextHit(ctx->frame(), ref.id, p.x, p.y).offset;
        auto session = SemanticPanel(access(*ctx->ui)).edit(ref.id);
        if (session && session->composing && offset > session->begin()) {
            auto end = session->begin() + static_cast<unsigned>(session->preedit.size());
            offset = offset < end ? session->begin()
                                  : offset - static_cast<unsigned>(session->preedit.size()) +
                                        (session->end() - session->begin());
        }
        offset = std::min(offset, static_cast<unsigned>(n.get()->value.size()));
        *out = new TextRange(this, offset, offset, n.get()->value, n.get()->textRevision);
        return S_OK;
    });
    Release();
    return h;
}
} // namespace
Provider* UiaBridge::Impl::provider(const NodeRef& ref, std::optional<std::uint64_t> instance) {
    if (!instance && !ref.id.empty()) {
        auto node = ui->semantics().get(ref);
        if (node) instance = node.get()->instance;
    }
    const auto generation = instance.value_or(0);
    for (auto p : providers) if (p->valid && p->ref == ref && p->instance == generation) return p;
    static std::atomic<int> serial{1};
    auto p = std::make_unique<Provider>(shared_from_this(), ref, serial++, generation);
    providers.push_back(p.get());
    return p.release();
}
void UiaBridge::Impl::observe() {
    if (observing) return;
    // Each semantic observer snapshots the tree around operations, so install
    // this one only once a client has requested the window's UIA root.
    std::weak_ptr<Impl> weak = shared_from_this();
    auto observed = ui->semantics().subscribe([weak](const SemanticEvent& event) {
        auto ctx = weak.lock(); if (!ctx || !ctx->alive) return;
        if (event.kind == SemanticEventKind::structureChanged) {
            for (auto p : ctx->providers) if (!p->root() && p->valid && FAILED(p->check())) {
                p->disconnecting = true; p->valid = false; UiaDisconnectProvider(p); p->disconnecting = false;
            }
        }
        if (!UiaClientsAreListening()) return;
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "hidden" && event.hidden) {
            auto n = ctx->eventNode(event); if (!n || (n.get()->role != Role::dialog && n.get()->role != Role::tooltip)) return;
            bool visible = !*event.hidden;
            EVENTID id = n.get()->role == Role::dialog ? (visible ? UIA_Window_WindowOpenedEventId : UIA_Window_WindowClosedEventId)
                : (visible ? UIA_ToolTipOpenedEventId : UIA_ToolTipClosedEventId);
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef();
            ctx->overlayEvents->post([p, id] { UiaRaiseAutomationEvent(p, id); p->Release(); });
        }
        if (event.kind == SemanticEventKind::menuOpened || event.kind == SemanticEventKind::menuClosed) {
            // The closed menu no longer exists as a node, so its closing is raised on the component it hung from.
            const bool opened = event.kind == SemanticEventKind::menuOpened;
            auto node = opened ? ctx->eventNode(event) : detail::SemanticPanel::closedMenuOwner(*ctx->ui, event);
            if (!node) return;
            auto p = ctx->provider(node.get()->ref, node.get()->instance); p->AddRef();
            ctx->overlayEvents->post([p, opened] { UiaRaiseAutomationEvent(p, opened ? UIA_MenuOpenedEventId : UIA_MenuClosedEventId); p->Release(); });
        }
        if (event.kind == SemanticEventKind::layoutChanged) {
            auto p = ctx->provider({}); p->AddRef();
            ctx->textEvents->post([p] {
                UiaRaiseAutomationEvent(p, UIA_LayoutInvalidatedEventId); p->Release(); });
        }
        if (event.kind == SemanticEventKind::textSelectionChanged) {
            auto n = ctx->eventNode(event); if (!n) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef();
            ctx->textEvents->post([p] {
                UiaRaiseAutomationEvent(p, UIA_Text_TextSelectionChangedEventId); p->Release(); });
        }
        if (event.kind == SemanticEventKind::textChanged) {
            auto n = ctx->eventNode(event); if (!n) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef();
            ctx->textEvents->post([p] {
                UiaRaiseAutomationEvent(p, UIA_Text_TextChangedEventId); p->Release(); });
        }
        if (event.kind == SemanticEventKind::focusChanged) {
            auto n = ctx->eventNode(event); if (!n) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef();
            ctx->focusEvents->post([p] {
                UiaRaiseAutomationEvent(p, UIA_AutomationFocusChangedEventId);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::structureChanged) {
            auto p = ctx->provider(event.ref); p->AddRef();
            ctx->structureEvents->post([p] {
                UiaRaiseStructureChangedEvent(p, StructureChangeType_ChildrenInvalidated, nullptr, 0);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "enabled") {
            auto n = ctx->eventNode(event); if (!n) return;
            auto raise = [&](const NodeSnapshot& node, bool parentChanged = false) {
                // A setting changed under a disabled parent leaves UIA's effective state unchanged.
                if (node.ref.item && !parentChanged) {
                    auto parent = detail::SemanticPanel::getExisting(*ctx->ui, {node.ref.id}, node.instance);
                    if (!parent || !parent.get()->enabled) return;
                }
                auto p = ctx->provider(node.ref, node.instance); p->AddRef(); bool enabled = node.enabled && (!parentChanged || n.get()->enabled);
                ctx->events->post([p, enabled] {
                    VARIANT before, after; VariantInit(&before); VariantInit(&after);
                    before.vt = after.vt = VT_BOOL; before.boolVal = enabled ? VARIANT_FALSE : VARIANT_TRUE; after.boolVal = enabled ? VARIANT_TRUE : VARIANT_FALSE;
                    UiaRaiseAutomationPropertyChangedEvent(p, UIA_IsEnabledPropertyId, before, after);
                    p->Release(); });
            };
            raise(*n.get());
            if (!event.ref.item) {
                // Semantic item.enabled is its own setting; changing the parent still changes UIA's items.
                auto children = ctx->ui->semantics().children(event.ref);
                if (children) for (const auto& ref : *children.get()) if (ref.item) {
                    auto item = detail::SemanticPanel::getExisting(*ctx->ui, ref, n.get()->instance);
                    if (!item || !item.get()->enabled) continue;
                    raise(*item.get(), true);
                }
            }
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "value") {
            auto n = ctx->eventNode(event); if (!n || n.get()->role != Role::textField) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef(); auto value = n.get()->value;
            ctx->events->post([p, value = std::move(value)] {
                VARIANT before, after; VariantInit(&before); VariantInit(&after);
                after.vt = VT_BSTR; after.bstrVal = bstr(value);
                UiaRaiseAutomationPropertyChangedEvent(p, UIA_ValueValuePropertyId, before, after); VariantClear(&after);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "name") {
            auto n = ctx->eventNode(event); if (!n) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef(); auto name = n.get()->name;
            ctx->events->post([p, name = std::move(name)] {
                VARIANT before, after; VariantInit(&before); VariantInit(&after);
                after.vt = VT_BSTR; after.bstrVal = bstr(name);
                UiaRaiseAutomationPropertyChangedEvent(p, UIA_NamePropertyId, before, after); VariantClear(&after);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "numericValue") {
            auto n = ctx->eventNode(event); if (!n || !n.get()->numericValue) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef(); double value = *n.get()->numericValue;
            ctx->events->post([p, value] {
                VARIANT before, after; VariantInit(&before); VariantInit(&after);
                after.vt = VT_R8; after.dblVal = value;
                UiaRaiseAutomationPropertyChangedEvent(p, UIA_RangeValueValuePropertyId, before, after);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "expanded") {
            auto n = ctx->eventNode(event); if (!n) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef(); bool expanded = n.get()->expanded;
            ctx->events->post([p, expanded] {
                VARIANT before, after; VariantInit(&before); VariantInit(&after);
                before.vt = after.vt = VT_I4;
                before.lVal = expanded ? ExpandCollapseState_Collapsed : ExpandCollapseState_Expanded;
                after.lVal = expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
                UiaRaiseAutomationPropertyChangedEvent(p, UIA_ExpandCollapseExpandCollapseStatePropertyId, before, after);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "selected") {
            auto n = ctx->eventNode(event); if (!n) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef(); bool selected = n.get()->selected;
            ctx->events->post([p, selected] {
                VARIANT before, after; VariantInit(&before); VariantInit(&after);
                before.vt = after.vt = VT_BOOL; before.boolVal = selected ? VARIANT_FALSE : VARIANT_TRUE; after.boolVal = selected ? VARIANT_TRUE : VARIANT_FALSE;
                UiaRaiseAutomationPropertyChangedEvent(p, UIA_SelectionItemIsSelectedPropertyId, before, after);
                if (selected) UiaRaiseAutomationEvent(p, UIA_SelectionItem_ElementSelectedEventId);
                p->Release(); });
        }
        if (event.kind == SemanticEventKind::propertyChanged && event.property == "checked") {
            auto n = ctx->eventNode(event); if (!n || !n.get()->checked) return;
            auto p = ctx->provider(event.ref, n.get()->instance); p->AddRef(); bool checked = *n.get()->checked;
            ctx->events->post([p, checked] {
                VARIANT oldValue, newValue; VariantInit(&oldValue); VariantInit(&newValue);
                oldValue.vt = newValue.vt = VT_I4;
                newValue.lVal = checked ? ToggleState_On : ToggleState_Off;
                oldValue.lVal = checked ? ToggleState_Off : ToggleState_On;
                UiaRaiseAutomationPropertyChangedEvent(p, UIA_ToggleToggleStatePropertyId, oldValue, newValue);
                p->Release(); });
        }
    });
    if (auto* active = observed.get()) {
        subscription = std::move(*active);
        observing = true;
    }
}
UiaBridge::UiaBridge(Ui& ui, HWND hwnd, std::function<const Frame&()> frame, RendererTestHooks* hooks)
    : impl_(std::make_shared<Impl>(ui, hwnd, std::move(frame), hooks)) {
    auto report = [weak = impl_->weak_from_this()](std::exception_ptr error) noexcept {
        if (auto ctx = weak.lock()) ctx->scheduleInternalError("UIA worker", std::move(error));
    };
    for (auto* queue : {&impl_->events, &impl_->focusEvents, &impl_->structureEvents,
                        &impl_->overlayEvents, &impl_->textEvents})
        *queue = std::make_shared<EventQueue>(report);
    impl_->comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
}
UiaBridge::~UiaBridge() { close(); }
LRESULT UiaBridge::getObject(WPARAM w, LPARAM l) {
    if (static_cast<LONG>(l) != UiaRootObjectId) return 0;
    impl_->observe();
    if (auto* hooks = impl_->hooks; hooks && hooks->internalErrorOnce == RendererTestHooks::InternalErrorSite::uiaWorker) {
        // Exercise the worker even when no external UIA client is listening.
        hooks->internalErrorOnce.reset();
        impl_->events->post([] { throw std::runtime_error("Injected UIA worker failure"); });
    }
    return UiaReturnRawElementProvider(impl_->hwnd, w, l, impl_->provider({}));
}
void UiaBridge::dispatch() { impl_->dispatch(); }
std::optional<UiaBridge::InternalError> UiaBridge::takeInternalError() {
    std::lock_guard lock(impl_->mutex);
    return std::exchange(impl_->internalError, std::nullopt);
}
void UiaBridge::close() {
    if (!impl_) return; auto ctx=impl_; { std::lock_guard lock(ctx->mutex); if (!ctx->alive) return; ctx->alive=false; }
    ctx->subscription = Subscription{}; ctx->dispatch(); UiaReturnRawElementProvider(ctx->hwnd,0,0,nullptr);
    for (auto p:ctx->providers) { p->disconnecting=true; p->valid=false; UiaDisconnectProvider(p); p->disconnecting=false; p->Release(); } ctx->providers.clear();
    ctx->identityAvailable = false;
    if (SUCCEEDED(ctx->comInit)) { CoUninitialize(); ctx->comInit = E_FAIL; }
}
}
