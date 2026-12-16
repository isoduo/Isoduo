#pragma once
// An X input method with neither an X server nor an input method framework, for tests of X11Ime (linux_x11_ime.cpp).
//
// It defines the Xlib functions X11Ime calls, and the test program's definitions take the place of libX11's, so this
// header belongs in exactly one source file of a test program. The test plays the input method: it calls the callbacks
// X11Ime registered with XCreateIC and XSetIMValues, and hands it the key press an input method sends with a commit.
#include "check.hpp"
#include "linux_x11_ime.hpp"
#include <X11/Xutil.h>
#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace test {
// What the faked functions know, shared by them and the test. One input method exists at a time.
struct XimServer {
    XIMStyle style = XIMPreeditCallbacks | XIMStatusNothing;  // the only style it supports
    XIMCallback disconnect{}, start{}, done{}, draw{}, caret{};
    int created = 0, destroyed = 0;  // input contexts
    XPoint spot{};
    std::string committed;  // what the next string lookup answers, in UTF-8
    Status status = XLookupChars;
    std::vector<std::unique_ptr<std::vector<std::pair<std::string, void*>>>> lists;  // XVaNestedList not yet freed
    int alive() const { return created - destroyed; }
};
inline XimServer xim;
}

extern "C" {
Bool XSupportsLocale(void) { return True; }
char* XSetLocaleModifiers(const char*) {
    static char modifiers[] = "";
    return modifiers;
}
XIM XOpenIM(Display*, struct _XrmHashBucketRec*, char*, char*) { return reinterpret_cast<XIM>(&test::xim); }
Status XCloseIM(XIM) { return 1; }
char* XSetIMValues(XIM method, ...) {  // only XNDestroyCallback is set
    va_list args;
    va_start(args, method);
    while (const char* name = va_arg(args, const char*)) {
        auto* value = va_arg(args, XIMCallback*);
        if (!std::strcmp(name, XNDestroyCallback)) test::xim.disconnect = *value;
    }
    va_end(args);
    return nullptr;
}
char* XGetIMValues(XIM method, ...) {  // only XNQueryInputStyle is asked
    static XIMStyle style;
    static XIMStyles styles{1, &style};
    style = test::xim.style;
    va_list args;
    va_start(args, method);
    while (const char* name = va_arg(args, const char*)) {
        auto** value = va_arg(args, XIMStyles**);
        if (!std::strcmp(name, XNQueryInputStyle)) *value = &styles;
    }
    va_end(args);
    return nullptr;
}
XVaNestedList XVaCreateNestedList(int unused, ...) {
    auto list = std::make_unique<std::vector<std::pair<std::string, void*>>>();
    va_list args;
    va_start(args, unused);
    while (const char* name = va_arg(args, const char*)) list->emplace_back(name, va_arg(args, void*));
    va_end(args);
    return test::xim.lists.emplace_back(std::move(list)).get();
}
int XFree(void* data) {  // the style list is static
    std::erase_if(test::xim.lists, [data](const auto& list) { return list.get() == data; });
    return 1;
}
static void takeAttributes(const void* nested) {
    for (const auto& [name, value] : *static_cast<const std::vector<std::pair<std::string, void*>>*>(nested)) {
        if (name == XNSpotLocation) test::xim.spot = *static_cast<XPoint*>(value);
        if (name == XNPreeditStartCallback) test::xim.start = *static_cast<XIMCallback*>(value);
        if (name == XNPreeditDoneCallback) test::xim.done = *static_cast<XIMCallback*>(value);
        if (name == XNPreeditDrawCallback) test::xim.draw = *static_cast<XIMCallback*>(value);
        if (name == XNPreeditCaretCallback) test::xim.caret = *static_cast<XIMCallback*>(value);
    }
}
XIC XCreateIC(XIM method, ...) {
    va_list args;
    va_start(args, method);
    while (const char* name = va_arg(args, const char*)) {
        if (!std::strcmp(name, XNPreeditAttributes)) takeAttributes(va_arg(args, void*));
        else (void)va_arg(args, unsigned long);  // XNInputStyle, XNClientWindow, XNFocusWindow
    }
    va_end(args);
    return reinterpret_cast<XIC>(static_cast<std::uintptr_t>(++test::xim.created));
}
void XDestroyIC(XIC) { ++test::xim.destroyed; }
char* XGetICValues(XIC, ...) { return nullptr; }  // XNFilterEvents: the caller's mask stays empty
char* XSetICValues(XIC context, ...) {
    va_list args;
    va_start(args, context);
    while (const char* name = va_arg(args, const char*)) {
        auto* value = va_arg(args, void*);
        if (!std::strcmp(name, XNPreeditAttributes)) takeAttributes(value);
    }
    va_end(args);
    return nullptr;
}
void XSetICFocus(XIC) {}
void XUnsetICFocus(XIC) {}
int XSelectInput(Display*, Window, long) { return 1; }
int Xutf8LookupString(XIC, XKeyPressedEvent*, char* buffer, int capacity, KeySym* symbol, Status* status) {
    const int size = static_cast<int>(test::xim.committed.size());
    *symbol = NoSymbol;
    if (size > capacity) {
        *status = XBufferOverflow;
        return size;
    }
    std::copy(test::xim.committed.begin(), test::xim.committed.end(), buffer);
    *status = test::xim.status;
    return size;
}
}

namespace test {
// An X11Ime connected to the fake input method, and the calls that method makes back.
class FakeInputContext {
public:
    explicit FakeInputContext(XIMStyle style = XIMPreeditCallbacks | XIMStatusNothing) {
        xim = XimServer{};
        xim.style = style;
        ime_ = std::make_unique<isoduo::detail::X11Ime>(reinterpret_cast<Display*>(&xim), Window{1}, 0L,
            [this](isoduo::detail::ImeEdit edit) { edits.push_back(std::move(edit)); });
    }
    isoduo::detail::X11Ime& ime() { return *ime_; }

    // The preedit callbacks, as the input method calls them.
    void start() {
        std::bit_cast<int (*)(XIC, XPointer, XPointer)>(xim.start.callback)(nullptr, xim.start.client_data, nullptr);
    }
    void done() { call(xim.done, nullptr); }
    // Replaces `length` characters at `first` with `text`, as multibyte or wide characters.
    void draw(int caret, int first, int length, const char* text) {
        std::string bytes = text ? text : "";
        XIMText value{};
        value.length = static_cast<unsigned short>(std::count_if(bytes.begin(), bytes.end(),
            [](char byte) { return (static_cast<unsigned char>(byte) & 0xc0) != 0x80; }));
        value.string.multi_byte = bytes.data();
        sendDraw(caret, first, length, text ? &value : nullptr);
    }
    void drawWide(int caret, int first, int length, std::wstring text) {
        XIMText value{};
        value.length = static_cast<unsigned short>(text.size());
        value.encoding_is_wchar = True;
        value.string.wide_char = text.data();
        sendDraw(caret, first, length, &value);
    }
    // Asks the client to move its caret; returns the position the client answers.
    int moveCaret(int position, XIMCaretDirection direction = XIMAbsolutePosition) {
        XIMPreeditCaretCallbackStruct change{position, direction, XIMIsPrimary};
        call(xim.caret, &change);
        return change.position;
    }
    void disconnect() { call(xim.disconnect, nullptr); }

    // The key press an input method sends with committed text has no keycode. Returns what lookup() answers, and the
    // text it hands back for an ordinary key.
    bool key(unsigned keycode, unsigned state, std::string committed, Status status, std::u16string& text) {
        xim.committed = std::move(committed);
        xim.status = status;
        XKeyEvent event{};
        event.keycode = keycode;
        event.state = state;
        return ime_->lookup(event, text);
    }
    void commit(std::string committed) {
        std::u16string text;
        check(key(0, 0, std::move(committed), XLookupChars, text), "The input method consumes its commit event");
    }

    // What X11Ime delivered to its owner since the test took it last.
    std::vector<isoduo::detail::ImeEdit> edits;
    std::vector<isoduo::detail::ImeEdit> take() { return std::exchange(edits, {}); }

private:
    static void call(const XIMCallback& callback, void* data) {
        check(callback.callback != nullptr, "X11Ime registered the callback");
        callback.callback(nullptr, callback.client_data, static_cast<XPointer>(data));
    }
    void sendDraw(int caret, int first, int length, XIMText* text) {
        XIMPreeditDrawCallbackStruct change{caret, first, length, text};
        call(xim.draw, &change);
    }
    std::unique_ptr<isoduo::detail::X11Ime> ime_;
};
}
