#include <isoduo/testing.hpp>
#include <cstdio>

namespace {
int fail(const char* message) {
    std::fprintf(stderr, "%s\n", message);
    return 1;
}

auto composePage(isoduo::Ui& ui) {
    isoduo::ComponentConfig config;
    config.id = "save";
    config.label = u"Save";
    return ui.addButton(std::move(config));
}
}

int main() {
    auto session = isoduo::TestingSession::create();
    if (!session) return fail("Headless session creation failed");
    auto ui = (*session.get())->ui();
    if (!ui) return fail("Owned UI unavailable");
    auto button = composePage(**ui.get());
    if (!button) return fail("Headless page composition failed");
    bool saved = false;
    if (!button.get()->bind([&]() -> isoduo::Result { saved = true; return {}; }))
        return fail("Could not bind the save action");
    auto target = (*session.get())->findOne(isoduo::Role::button, u"Save");
    if (!target || !(*session.get())->perform(*target.get(), isoduo::Verb::invoke) || !saved)
        return fail("Semantic invocation did not save");
    session.value.reset();
    if (button.get()->describe().status != isoduo::Status::notFound)
        return fail("Owned UI survived session destruction");

    auto applicationUi = isoduo::Ui::create();
    if (!applicationUi) return fail("Application UI creation failed");
    auto borrowed = isoduo::TestingSession::borrow(**applicationUi.get());
    if (!borrowed) return fail("Could not borrow application UI");
    auto borrowedUi = (*borrowed.get())->ui();
    if (!borrowedUi || *borrowedUi.get() != applicationUi.get()->get())
        return fail("TestingSession did not expose the application UI");
    auto applicationButton = composePage(**borrowedUi.get());
    if (!applicationButton) return fail("Borrowed page composition failed");
    borrowed.value.reset();
    if (!applicationButton.get()->describe()) return fail("Detaching removed the application page");
}
