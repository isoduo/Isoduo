#pragma once
#include "isoduo/semantics.hpp"
#include <exception>
#include <memory>

typedef struct _GMainContext GMainContext;

namespace isoduo::detail {
class LinuxWindow;
struct RendererTestHooks;
class LinuxAccessibility {
public:
    LinuxAccessibility(GMainContext*, Ui&, LinuxWindow&, const Frame&, std::u16string_view title, const bool& closing,
                       RendererTestHooks* hooks = nullptr);
    ~LinuxAccessibility();
    void title(std::u16string_view value);
    void flushLayout();
    std::exception_ptr takeHandlerFailure();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
