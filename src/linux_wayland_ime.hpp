#pragma once
#include "ime.hpp"
#include <functional>

struct wl_callback;
struct wl_display;
struct wl_registry;
struct wl_seat;
struct wl_surface;
struct zwp_text_input_manager_v3;
struct zwp_text_input_v3;
struct zwp_text_input_v3_listener;

namespace isoduo::detail {
struct WaylandImeTestAccess;
class WaylandIme {
public:
    WaylandIme(wl_display*, std::function<void(ImeEdit)> deliver);
    ~WaylandIme();
    void bind(wl_registry*, std::uint32_t name);
    void seat(wl_seat*);
    void surface(wl_surface* surface) { surface_ = surface; }
    void update(const std::optional<ImeState>&, Rect surfaceCaret, bool externalChange);
    bool refreshCaret();

private:
    friend struct WaylandImeTestAccess;  // tests/wayland_text_input_fixture.hpp drives the listener without a compositor
    void createInput();
    void commit();
    void syncEnable();
    void done(std::uint32_t serial);
    static const zwp_text_input_v3_listener listener_;

    struct Surrounding {
        std::string text;
        int anchor, cursor;
        bool operator==(const Surrounding&) const = default;
    };
    std::function<void(ImeEdit)> deliver_;
    wl_display* display_;
    // Outstanding while the compositor may not have handled the current target's enable.
    wl_callback* enableSync_ = nullptr;
    zwp_text_input_manager_v3* manager_ = nullptr;
    zwp_text_input_v3* input_ = nullptr;
    wl_seat* seat_ = nullptr;
    wl_surface* surface_ = nullptr;
    bool entered_ = false;
    std::uint64_t target_ = 0;  // the tag of the current enable cycle, which HostSession checks every edit against
    std::uint32_t serial_ = 0, enabledAt_ = 0, surroundingAt_ = 0;
    std::optional<Surrounding> surrounding_;
    std::optional<Rect> caret_;
    ImeEdit pending_;
    std::u16string preedit_;  // what the current target shows as its preedit, as the input method last said
    // The preedit the previous target still showed when it lost the input method. The framework writes it into that
    // field itself, so the input method's own commit of the same text, which can arrive after the next target is
    // enabled, must not reach the new target. The first batch that carries text uses it up.
    std::u16string retiredPreedit_;
};
}
