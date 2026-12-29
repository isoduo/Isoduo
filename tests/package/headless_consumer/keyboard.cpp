#include <isoduo/testing.hpp>
#include <cstdio>
#include <vector>

namespace {
using namespace isoduo;

int fail(const char* message) {
    std::fprintf(stderr, "%s\n", message);
    return 1;
}

int keyboard(TestingSession& session) {
    auto& ui = **session.ui().get();
    ComponentConfig config;
    config.id = "first";
    auto first = ui.addButton(config);
    config.id = "second";
    auto second = ui.addButton(config);
    std::vector<int> calls;
    if (!first || !second ||
        !first.get()->bind([&] { calls.push_back(1); return Result{}; }) ||
        !second.get()->bind([&] { calls.push_back(2); return Result{}; }))
        return fail("Could not configure buttons");

    if (!session.keyDown({Key::tab}) || !session.keyDown({Key::enter}) ||
        calls != std::vector{1})
        return fail("Tab did not focus the first button or Enter did not activate on press");
    if (!session.keyUp(Key::enter) || !session.keyDown({Key::tab}) ||
        !session.keyDown({Key::space}) || calls != std::vector{1})
        return fail("Space activated before release");
    if (!session.keyUp(Key::space) || calls != std::vector{1, 2})
        return fail("Space release did not activate the second button");
    if (!session.keyDown({Key::space}) || !session.keyDown({Key::tab, true}) ||
        !session.keyUp(Key::space) || calls != std::vector{1, 2})
        return fail("Focus traversal did not clear the pending activation");
    return 0;
}

class TestClipboard final : public Clipboard {
public:
    TestClipboard(std::u16string text, std::vector<int>& calls)
        : text_(std::move(text)), calls_(calls) {}
    bool failRead = false;

private:
    bool writeText(std::u16string_view text) override {
        calls_.push_back(3);
        text_ = text;
        return true;
    }
    Query<std::u16string> readText() override {
        calls_.push_back(1);
        if (failRead) return {Status::failed, u"Service unavailable", {}};
        return {Status::ok, {}, text_};
    }

    std::u16string text_;
    std::vector<int>& calls_;
};

int textServices() {
    std::vector<int> firstCalls, secondCalls;
    std::u16string firstValue, secondValue;
    auto firstClipboard = std::make_unique<TestClipboard>(u"A\r\n\u7E41", firstCalls);
    auto secondClipboard = std::make_unique<TestClipboard>(u"B\r\u9AD4", secondCalls);
    auto& secondService = *secondClipboard;
    auto first = TestingSession::createWithClipboard(std::move(firstClipboard));
    auto second = TestingSession::createWithClipboard(std::move(secondClipboard));
    if (!first || !second) return fail("Could not create isolated sessions");
    auto& left = **first.get();
    auto& right = **second.get();
    ComponentConfig config;
    config.id = "editor";
    auto leftField = (**left.ui().get()).addTextField(config);
    auto rightField = (**right.ui().get()).addTextField(config);
    if (!leftField || !rightField || !leftField.get()->focus() || !rightField.get()->focus())
        return fail("Could not focus isolated editors");
    auto subscribe = [](std::function<void()>) { return [] {}; };
    if (!leftField.get()->connectSource({[&] { return firstValue; }, subscribe}) ||
        !rightField.get()->connectSource({[&] { return secondValue; }, subscribe}) ||
        !leftField.get()->connectImmediate([&](const Change<TextFieldHandle>& change) {
            firstCalls.push_back(2);
            firstValue = change.value;
            return Result{};
        }) ||
        !rightField.get()->connectImmediate([&](const Change<TextFieldHandle>& change) {
            secondValue = change.value;
            return Result{};
        }))
        return fail("Could not connect application write services");
    auto valueIs = [](const TextFieldHandle& field, std::u16string_view expected) {
        auto value = field.draft();
        return value && *value.get() == expected;
    };
    if (!left.textInput(u"\u4F60\U0001F642") || !left.keyDown({Key::other, false, true, false, u'A'}) ||
        !left.textInput(u"\u597D") || !valueIs(*leftField.get(), u"\u597D"))
        return fail("Committed multilingual text did not replace the keyboard selection");
    firstCalls.clear();
    constexpr KeyPress paste{Key::other, false, true, false, u'V'};
    secondService.failRead = true;
    if (!left.keyDown(paste) || !valueIs(*leftField.get(), u"\u597DA \u7E41") ||
        right.keyDown(paste).status != Status::failed || !valueIs(*rightField.get(), u"") ||
        firstCalls != std::vector{1, 2} || secondCalls != std::vector{1})
        return fail("Paste normalization, callback order or failure isolation failed");
    secondService.failRead = false;
    if (!right.keyDown(paste) || !valueIs(*rightField.get(), u"B \u9AD4") ||
        !rightField.get()->readOnly(true) || right.textInput(u"x").status != Status::readOnly ||
        !valueIs(*rightField.get(), u"B \u9AD4"))
        return fail("Service recovery or read-only admission failed");
    if (!left.keyDown({Key::other, false, true, false, u'A'}) ||
        !left.keyDown({Key::other, false, true, false, u'C'}) ||
        firstCalls != std::vector{1, 2, 3} || secondCalls != std::vector{1, 1})
        return fail("Copy reached the wrong clipboard");
    first.value.reset();
    if (leftField.get()->draft().status != Status::notFound || !valueIs(*rightField.get(), u"B \u9AD4"))
        return fail("Session destruction affected the surviving editor");
    return 0;
}
}

int main(int argc, char**) {
    if (argc > 1) return textServices();
    auto session = isoduo::TestingSession::create();
    if (!session) return fail("Could not create session");
    return keyboard(**session.get());
}
