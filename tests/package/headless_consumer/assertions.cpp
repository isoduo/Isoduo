#include <isoduo/testing_gtest.hpp>
#include <isoduo/layout.hpp>
#include <gtest/gtest-spi.h>

namespace {
using namespace isoduo;
using namespace isoduo::testing;

TEST(TestingAssertions, SemanticName) {
    auto created = TestingSession::create();
    ASSERT_TRUE(created);
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    ASSERT_TRUE(ui.addButton({.id = "save", .label = u"Save"}));

    EXPECT_TRUE(hasName(session, {"save"}, u"Save"));
    EXPECT_TRUE(hasName(session, {"save"}, u"Cancel", false));
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(hasName(session, {"save"}, u"Cancel")),
        "target \"save\": status ok, name actual u\"Save\", expected u\"Cancel\"");
}

TEST(TestingAssertions, SemanticText) {
    auto created = TestingSession::create();
    ASSERT_TRUE(created);
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto field = ui.addTextField({.id = "name", .label = u"Display name"});
    ASSERT_TRUE(field);
    ASSERT_TRUE(field.get()->connectSource({[] { return std::u16string(u"Ada"); },
                                            [](std::function<void()>) { return [] {}; }}));

    EXPECT_TRUE(hasText(session, {"name"}, u"Ada"));
    EXPECT_TRUE(hasName(session, {"name"}, u"Display name"));
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(hasText(session, {"name"}, u"Ada", false)),
        "target \"name\": status ok, text actual u\"Ada\", expected anything except u\"Ada\"");
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(hasText(session, {"missing"}, u"Ada", false)),
        "target \"missing\": status notFound, text actual unavailable");
}

class FixedTextMeasure : public TextMeasure {
    TextRun measureText(std::u16string_view text, int) override {
        TextRun run;
        for (unsigned offset = 0; offset <= text.size(); ++offset)
            run.stops.emplace_back(offset, static_cast<float>(offset) * 8);
        run.width = run.stops.back().second;
        return run;
    }
    int measureLineHeight(int pixels) override { return pixels; }
};

TEST(TestingAssertions, VisibilityAndEnabledState) {
    auto created = TestingSession::create();
    ASSERT_TRUE(created);
    auto& session = **created.get();
    auto& ui = **session.ui().get();
    auto button = ui.addButton({.id = "save", .label = u"Save"});
    ASSERT_TRUE(button);

    EXPECT_TRUE(isVisible(session, u"Save", false));
    EXPECT_TRUE(isEnabled(session, u"Save"));
    ASSERT_TRUE(button.get()->enable(false));
    EXPECT_TRUE(isEnabled(session, u"Save", false));

    FixedTextMeasure measure;
    ScrollState scroll;
    auto frame = arrange(layout::component(*button.get()), ui, webAppearance(), measure, 640, 480, 1, scroll);
    ASSERT_TRUE(frame.result);
    EXPECT_TRUE(isVisible(session, u"Save"));

    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(isEnabled(session, u"Missing", false)),
        "target u\"Missing\": status notFound, enabled actual unavailable, expected false");
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(isVisible(session, u"Missing", false)),
        "target u\"Missing\": status notFound, visible actual unavailable, expected false");
    ASSERT_TRUE(ui.addButton({.id = "other", .label = u"Save"}));
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(isEnabled(session, u"Save", false)),
        "target u\"Save\": status invalidValue, enabled actual unavailable, expected false");
    EXPECT_NONFATAL_FAILURE(EXPECT_TRUE(isVisible(session, u"Save", false)),
        "target u\"Save\": status invalidValue, visible actual unavailable, expected false");

    ::testing::TestPartResultArray failures;
    {
        ::testing::ScopedFakeTestPartResultReporter capture(
            ::testing::ScopedFakeTestPartResultReporter::INTERCEPT_ONLY_CURRENT_THREAD, &failures);
        [&] { ASSERT_TRUE(isEnabled(session, u"Save", false)); }();
    }
    ASSERT_EQ(failures.size(), 1);
    EXPECT_TRUE(failures.GetTestPartResult(0).fatally_failed());
}
}
