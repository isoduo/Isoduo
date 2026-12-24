#pragma once
#include "isoduo/semantics.hpp"
#include <exception>
#include <memory>
#include <type_traits>

typedef struct _GMainContext GMainContext;

namespace isoduo::detail {
class LinuxWindow;
struct RendererTestHooks;
class LinuxAccessibility {
public:
    LinuxAccessibility(GMainContext*, Ui&, LinuxWindow&, const Frame&, std::u16string_view title, const bool& closing,
                       RendererTestHooks* hooks = nullptr);
    // impl_ is shared only so a running callback can keep Impl alive; the bridge itself is not shareable.
    LinuxAccessibility(const LinuxAccessibility&) = delete;
    LinuxAccessibility& operator=(const LinuxAccessibility&) = delete;
    ~LinuxAccessibility();
    void title(std::u16string_view value);
    void flushLayout();
    std::exception_ptr takeHandlerFailure();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
static_assert(!std::is_copy_constructible_v<LinuxAccessibility> && !std::is_copy_assignable_v<LinuxAccessibility>,
              "two bridges must not share one AT-SPI object tree");
}
