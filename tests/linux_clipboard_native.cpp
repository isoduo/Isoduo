// Interactive clipboard probe. Run on a native desktop alongside a clipboard
// peer. The application logs observable field changes and style spans.
#include "check.hpp"
#include "clipboard_text.hpp"
#include "isoduo/desktop.hpp"
#include "isoduo/semantics.hpp"
#include "utf.hpp"

using namespace isoduo;
using isoduo::detail::utf8FromUtf16;
using test::check;

int main(int argc, char** argv) {
    if (argc != 2 && argc != 4) return 2;
    const std::string_view mode = argv[1];
    const bool automated = argc == 4;
    const std::string_view scenario = automated ? argv[3] : "";
    if (automated && (mode != "source" && mode != "target")) return 2;
    if (automated && std::string_view(argv[2]) != "x11" && std::string_view(argv[2]) != "wayland") return 2;
    const bool large = automated ? scenario == "large" || scenario == "truncated" : mode == "large";
    const bool plain = mode == "plain" || scenario == "plain" || (automated && large) ||
                       (mode == "target" && scenario == "text-only");
    const bool source = automated ? mode == "source" : large || mode == "source" || mode == "readonly";
    RichText expected{u"\u7e41\u9ad4\u4e2d\u6587 Isoduo", {}};
    if (automated && large) {
        expected.text.clear();
        for (int line = 0; line < 240; ++line) {
            expected.text.append(100, u'\u6f22');
            expected.text.push_back(u'\n');
        }
        expected.text.append(u"end");
    }
    if (!large && !plain)
        expected.spans = {{.start = 0, .length = 4, .bold = true, .color = "teal"}};
    auto uiOwner = test::createUi(); auto& ui = *uiOwner;
    ScrollState scroll;
    ComponentConfig config{.id = "clipboard", .label = u"Clipboard", .value = u"replace me"};
    config.rich = !plain;
    config.multiline = !plain || large;
    config.visibleLines = 4;
    config.maxLength = 120000;
    auto field = ui.addTextField(config).value.value();
    RichText initial{large ? std::u16string(24000, u'漢') : source ? u"繁體中文\nIsoduo" : u"replace me", {}};
    if (source && !large) initial.spans = {{.start = 0, .length = 4, .bold = true, .color = "teal"}};
    if (automated) {
        initial = source ? expected : RichText{u"replace me", {}};
        if (source && scenario == "truncated") initial.text.pop_back();
    }
    auto subscribe = [](std::function<void()>) { return [] {}; };
    if (plain) {
        check(bool(field.connectSource({[&] { return initial.text; }, subscribe})), "plain source");
        check(bool(field.connectConfirmed([](auto&) { return Result{}; })), "plain write timing");
    } else {
        check(bool(field.connectRichSource({[&] { return initial; }, subscribe})), "rich source");
        check(bool(field.connectRichConfirmed([](auto&) { return Result{}; })), "rich write timing");
    }
    if (mode == "readonly") check(bool(field.readOnly(true)), "read-only field");
    check(bool(field.focus()), "initial focus");
    std::optional<ButtonHandle> copy;
    bool copied = false;
    if (automated && source) {
        copy = test::requireValue(ui.addButton({.id = "copy", .label = u"Copy payload"}));
        check(bool(copy->bind([&] {
            check(bool(field.select(0, static_cast<unsigned>(initial.text.size()))), "Select the entire payload");
            check(bool(field.copy()), "Copy to the native clipboard");
            copied = true;
            std::cout << "Copy accepted" << std::endl;
            return Result{};
        })), "Connect copy action");
        check(bool(ui.addShortcut({.letter = u'G', .ctrl = true}, *copy)), "Bind copy action");
    }
    const auto readValue = [&] {
        return plain ? RichText{test::requireValue(field.draft()), {}} : test::requireValue(field.richValue());
    };
    auto log = [&] {
        const auto value = readValue();
        std::cout << "Value size " << value.text.size() << " [";
        for (char ch : utf8FromUtf16(value.text.substr(0, 40))) {
            if (ch == '\n') std::cout << "\\n";
            else std::cout << ch;
        }
        std::cout << ']';
        for (const auto& span : value.spans)
            std::cout << " span " << span.start << ' ' << span.length << ' ' << span.bold << span.italic << span.underline << ' ' << span.color;
        std::cout << std::endl;
    };
    auto events = test::requireValue(ui.semantics().subscribe([&](const SemanticEvent& event) {
        if (event.ref.id == "clipboard" && (event.kind == SemanticEventKind::textChanged ||
            (event.kind == SemanticEventKind::propertyChanged && event.property == "styles"))) {
            log();
            if (automated && !source) {
                const auto value = readValue();
                if (value == expected) std::cout << "Exact payload" << std::endl;
                if (scenario == "truncated" && value.spans.empty() &&
                    value.text.size() + 1 == expected.text.size() && expected.text.starts_with(value.text))
                    std::cout << "Truncated payload" << std::endl;
            }
        }
        if (event.kind == SemanticEventKind::menuOpened) std::cout << "Menu opened" << std::endl;
    }));
    DesktopConfig desktop{.title = u"Isoduo Clipboard", .width = 480, .height = 320};
    if (automated) {
        desktop.title = source ? u"Isoduo Clipboard Source" : u"Isoduo Clipboard Target";
        desktop.backend = std::string_view(argv[2]) == "x11" ? DesktopBackendKind::x11 : DesktopBackendKind::wayland;
        desktop.platformAccessibilityEnabled = false;
    }
    desktop.onDiagnostic = [](const RenderDiagnostic& event) {
        if (event.code == "clipboard.transfer_failed")
            std::cout << event.code << ": " << event.nativeMessage << std::endl;
    };
    auto created = Desktop::create(ui, webAppearance(), [&] {
        // Keep the source's event loop free to serve incremental requests
        // without painting the selected large document.
        if (copied) return layout::column({layout::component(*copy)});
        if (copy) return layout::column({layout::component(field), layout::component(*copy)});
        return layout::column({layout::component(field)});
    }, scroll, desktop);
    if (!created.desktop) {
        if (created.failure) std::cerr << utf8FromUtf16(created.failure->message) << '\n';
        return 1;
    }
    if (mode == "host-claim") {
        auto page = [&] { return layout::component(field); };
        auto second = Desktop::create(ui, webAppearance(), page, scroll, desktop);
        check(second.status == Status::busy && !second.desktop && !second.failure, "Second desktop refused");
        check(runDesktop(ui, webAppearance(), page, scroll, desktop).status == Status::busy, "Second run refused");
        created.desktop->post([] { std::cout << "First host processed post" << std::endl; });
    }
    const auto& caps = created.desktop->capabilities();
    auto* window = created.desktop->nativeWindow();
    if (automated && (!window || window->backend != desktop.backend)) return 1;
    std::cout << "Window " << window->windowId << " backend " << static_cast<int>(window->backend) << ' '
              << utf8FromUtf16(caps.version) << ' ' << utf8FromUtf16(caps.renderer) << std::endl;
    if (mode == "blocked-cut") {
        check(window->backend == DesktopBackendKind::wayland && bool(field.select(0, 10)), "Wayland selection before native input");
        check(field.cut().status == Status::failed && test::requireValue(field.richValue()) == initial,
              "a Wayland cut without native input fails with its selection intact");
        std::cout << "PASS Wayland cut rejected before native input\n";
        return 0;
    }
    log();
    if (source && !large) {
        // A copy of the whole source value: the peer must read exactly these UTF-8 bytes (LF line breaks).
        std::cout << "Expected offer";
        for (unsigned char ch : utf8FromUtf16(test::copiedClipboardText(initial.text, test::ClipboardSeam::linuxDesktop)))
            std::cout << ' ' << "0123456789abcdef"[ch >> 4] << "0123456789abcdef"[ch & 15];
        std::cout << std::endl;
    }
    auto result = created.desktop->run();
    std::cout << "Final ";
    log();
    if (result.status != Status::ok) return 1;
    if (automated && !source && readValue() != expected) {
        std::cerr << "Clipboard payload mismatch\n";
        return 3;
    }
    return 0;
}
