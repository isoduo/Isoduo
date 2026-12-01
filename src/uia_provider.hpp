#pragma once
#include <windows.h>
#include <exception>
#include <memory>
#include <functional>
#include <optional>
namespace isoduo { class Ui; struct Frame; }
namespace isoduo::detail {
struct RendererTestHooks;
class UiaBridge {
public:
    struct Impl;
    struct InternalError {
        const char* where;
        std::exception_ptr exception;
    };
    UiaBridge(Ui&, HWND, std::function<const Frame&()>, RendererTestHooks*);
    ~UiaBridge();
    LRESULT getObject(WPARAM, LPARAM);
    std::optional<InternalError> takeInternalError();
    void dispatch();
    void close();
private:
    std::shared_ptr<Impl> impl_;
};
constexpr UINT uiaDispatchMessage = WM_APP + 46;
}
