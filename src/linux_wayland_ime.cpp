#include "linux_wayland_ime.hpp"
#include "text-input-v3-client-protocol.h"
#include "utf.hpp"
#include <glib.h>
#include <algorithm>
#include <utility>

namespace isoduo::detail {
WaylandIme::WaylandIme(wl_display* display, std::function<void(ImeEdit)> deliver)
    : deliver_(std::move(deliver)), display_(display) {}
WaylandIme::~WaylandIme() {
    if (enableSync_) wl_callback_destroy(enableSync_);
    if (input_) zwp_text_input_v3_destroy(input_);
    if (manager_) zwp_text_input_manager_v3_destroy(manager_);
}
void WaylandIme::bind(wl_registry* registry, std::uint32_t name) {
    if (manager_) return;
    manager_ = static_cast<zwp_text_input_manager_v3*>(
        wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, 1));
    createInput();
}
void WaylandIme::seat(wl_seat* seat) {
    seat_ = seat;
    createInput();
}
void WaylandIme::createInput() {
    if (!manager_ || !seat_ || input_) return;
    input_ = zwp_text_input_manager_v3_get_text_input(manager_, seat_);
    if (input_) zwp_text_input_v3_add_listener(input_, &listener_, this);
}
void WaylandIme::commit() {
    zwp_text_input_v3_commit(input_);
    ++serial_;
}
// A text-input enable resets the pending preedit_string, commit_string and delete_surrounding_text state, but events the
// compositor sent before it handled the enable are still on their way. The compositor answers wl_display.sync after
// every earlier request, and events arrive in the order it sent them, so the answer marks where those events end.
void WaylandIme::syncEnable() {
    static constexpr wl_callback_listener listener{[](void* data, wl_callback* callback, std::uint32_t) {
        auto& ime = *static_cast<WaylandIme*>(data);
        // What still waits for a `done` was sent before the enable was handled: the new target's `done` must not
        // carry it.
        ime.pending_ = {};
        ime.enableSync_ = nullptr;
        wl_callback_destroy(callback);
    }};
    if (enableSync_) wl_callback_destroy(enableSync_);
    enableSync_ = wl_display_sync(display_);
    if (enableSync_) wl_callback_add_listener(enableSync_, &listener, this);
}
bool WaylandIme::refreshCaret() {
    if (!entered_ || !target_ || !caret_) return false;
    caret_.reset();
    return true;
}
void WaylandIme::update(const std::optional<ImeState>& state, Rect surfaceCaret, bool externalChange) {
    if (!entered_) return;
    const auto next = state ? state->target : 0;
    const bool changed = target_ != next;
    if (changed) {
        if (target_) {
            zwp_text_input_v3_disable(input_);
            commit();
            retiredPreedit_ = std::exchange(preedit_, {});
        }
        target_ = next;
        pending_ = {};
        caret_.reset();
        surrounding_.reset();
        if (!state) return;
        zwp_text_input_v3_enable(input_);
        zwp_text_input_v3_set_content_type(input_,
            state->multiline ? ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE : ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
            ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
    }
    if (!state) return;
    const bool moved = caret_ != surfaceCaret;
    if (moved) {
        zwp_text_input_v3_set_cursor_rectangle(input_, surfaceCaret.x, surfaceCaret.y, surfaceCaret.w, surfaceCaret.h);
        caret_ = surfaceCaret;
    }
    // A protocol message is limited to 4000 bytes. Keep the full selection where it fits.
    const auto text = utf8FromUtf16(state->text);
    const std::u16string_view utf16 = state->text;
    const auto anchor = utf8FromUtf16(utf16.substr(0, state->anchor)).size();
    const auto cursor = utf8FromUtf16(utf16.substr(0, state->cursor)).size();
    const auto first = std::min(anchor, cursor), last = std::max(anchor, cursor);
    constexpr std::size_t limit = 4000;
    bool surroundingChanged = false;
    if (last - first <= limit) {
        auto start = first > (limit - (last - first)) / 2 ? first - (limit - (last - first)) / 2 : 0;
        if (text.size() - start < limit) start = text.size() > limit ? text.size() - limit : 0;
        while (start < first && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80) ++start;
        auto end = std::min(text.size(), start + limit);
        while (end > last && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        Surrounding surrounding{text.substr(start, end - start), static_cast<int>(anchor - start),
                                static_cast<int>(cursor - start)};
        surroundingChanged = surrounding_ != surrounding;
        if (surroundingChanged) {
            if (externalChange && !changed)
                zwp_text_input_v3_set_text_change_cause(input_, ZWP_TEXT_INPUT_V3_CHANGE_CAUSE_OTHER);
            zwp_text_input_v3_set_surrounding_text(input_, surrounding.text.c_str(), surrounding.cursor, surrounding.anchor);
            surrounding_ = std::move(surrounding);
        }
    } else if (surrounding_) {
        // Clear an earlier snapshot when the complete selection cannot be represented.
        zwp_text_input_v3_set_surrounding_text(input_, "", 0, 0);
        surrounding_.reset();
        surroundingChanged = true;
    }
    if (changed || moved || surroundingChanged) commit();
    if (changed) {
        enabledAt_ = serial_;
        syncEnable();
    }
    if (surroundingChanged) surroundingAt_ = serial_;
}
void WaylandIme::done(std::uint32_t serial) {
    auto edit = std::exchange(pending_, {});
    // The input method answers a disable with a commit of its own composition. The framework has already written the
    // composition into the old field, so the commit that repeats it is the old field's.
    const bool carriesText = !edit.commit.empty() || !edit.preedit.empty() || edit.deleteBefore || edit.deleteAfter;
    const auto retired = carriesText ? std::exchange(retiredPreedit_, {}) : std::u16string{};
    // Older geometry updates still belong to the same editor. A batch from before enable belongs to a different editor
    // and must never land in the current one. The serial does not show all of those: a compositor commits a disabled
    // field's composition while it handles the disable and may send that `done` only after it has the next enable.
    // So a batch that ends before the enable's sync is answered is an earlier editor's too.
    if (!entered_ || !target_ || enableSync_ || (serial - enabledAt_) >= (std::uint32_t{1} << 31)) return;
    // Delete offsets refer to surrounding text, not to the cursor rectangle.
    if ((edit.deleteBefore || edit.deleteAfter) &&
        (!surrounding_ || (serial - surroundingAt_) >= (std::uint32_t{1} << 31))) return;
    if (!retired.empty() && edit.commit == retired) {
        edit.commit.clear();
        // What is left of the batch is the old composition's clearing, which the new target has nothing to clear.
        if (!edit.deleteBefore && !edit.deleteAfter && edit.preedit.empty()) return;
    }
    // Mutter also acknowledges client state with a bare done event.
    if (!edit.replacePreedit && edit.commit.empty() && !edit.deleteBefore && !edit.deleteAfter) return;
    if (edit.replacePreedit) preedit_ = edit.preedit;
    else if (!edit.commit.empty()) preedit_.clear();
    edit.target = target_;
    deliver_(std::move(edit));
}
const zwp_text_input_v3_listener WaylandIme::listener_{
    [](void* data, zwp_text_input_v3*, wl_surface* surface) {
        auto& ime = *static_cast<WaylandIme*>(data);
        ime.entered_ = surface == ime.surface_;
    },
    [](void* data, zwp_text_input_v3*, wl_surface*) {
        auto& ime = *static_cast<WaylandIme*>(data);
        ime.entered_ = false;
        ime.target_ = 0;
        ime.pending_ = {};
        ime.preedit_.clear();
        ime.retiredPreedit_.clear();
    },
    [](void* data, zwp_text_input_v3*, const char* text, std::int32_t begin, std::int32_t end) {
        auto& pending = static_cast<WaylandIme*>(data)->pending_;
        const std::string_view value = text ? text : "";
        const auto nativeCursor = end >= 0 ? end : begin;
        if (!g_utf8_validate(value.data(), value.size(), nullptr)) return;
        auto byte = nativeCursor < 0 ? value.size() : std::min(value.size(), static_cast<std::size_t>(nativeCursor));
        while (byte < value.size() && (static_cast<unsigned char>(value[byte]) & 0xc0) == 0x80) --byte;
        pending.preedit = utf16FromUtf8(value);
        pending.cursor = static_cast<unsigned>(utf16FromUtf8(value.substr(0, byte)).size());
        pending.replacePreedit = true;
    },
    [](void* data, zwp_text_input_v3*, const char* text) {
        if (!text || g_utf8_validate(text, -1, nullptr))
            static_cast<WaylandIme*>(data)->pending_.commit = utf16FromUtf8(text ? text : "");
    },
    [](void* data, zwp_text_input_v3*, std::uint32_t before, std::uint32_t after) {
        auto& pending = static_cast<WaylandIme*>(data)->pending_;
        pending.deleteBefore = before;
        pending.deleteAfter = after;
    },
    [](void* data, zwp_text_input_v3*, std::uint32_t serial) { static_cast<WaylandIme*>(data)->done(serial); }
};
}
