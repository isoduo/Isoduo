#include "core_internal.hpp"
#include <gmock/gmock.h>

namespace {
using namespace isoduo;

// AC06. Only translated input uses the host entry points. Observe the actions
// at the application boundary, including unexpected calls between presses.
TEST(Button, buttonActivatesOncePerPress) {
    testing::StrictMock<testing::MockFunction<Result()>> applies;
    testing::StrictMock<testing::MockFunction<Result()>> resets;
    auto ui = Ui::create();
    ASSERT_TRUE(ui);
    auto apply = (*ui.get())->addButton({.id = "apply", .label = u"Apply"});
    auto reset = (*ui.get())->addButton({.id = "reset", .label = u"Reset"});
    ASSERT_TRUE(apply);
    ASSERT_TRUE(reset);
    ASSERT_TRUE(apply.get()->bind(applies.AsStdFunction()));
    ASSERT_TRUE(reset.get()->bind(resets.AsStdFunction()));
    ASSERT_TRUE(apply.get()->focus());
    auto& input = detail::access(**ui.get());

    EXPECT_CALL(applies, Call()).Times(1);
    ASSERT_TRUE(input.keyDown({.key = Key::enter}));
    ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&applies));
    EXPECT_TRUE(input.keyDown({.key = Key::enter, .repeat = true}));
    EXPECT_TRUE(input.keyUp(Key::enter));

    ASSERT_TRUE(input.keyDown({.key = Key::space}));
    EXPECT_TRUE(input.keyDown({.key = Key::space, .repeat = true}));
    EXPECT_CALL(applies, Call()).Times(1);
    ASSERT_TRUE(input.keyUp(Key::space));
    ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&applies));
    EXPECT_TRUE(input.keyUp(Key::space));

    ASSERT_TRUE(input.pointerDown("apply"));
    EXPECT_TRUE(input.pointerUp("reset"));
    ASSERT_TRUE(input.pointerDown("apply"));
    EXPECT_CALL(applies, Call()).Times(1);
    ASSERT_TRUE(input.pointerUp("apply"));
    ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&applies));

    ASSERT_TRUE(input.keyDown({.key = Key::space}));
    input.cancelInput();
    EXPECT_TRUE(input.keyUp(Key::space));
    ASSERT_TRUE(input.pointerDown("apply"));
    input.cancelInput();
    EXPECT_TRUE(input.pointerUp("apply"));

    ASSERT_TRUE(input.keyDown({.key = Key::space}));
    ASSERT_TRUE(reset.get()->focus());
    EXPECT_TRUE(input.keyUp(Key::space));

    ASSERT_TRUE(apply.get()->enable(false));
    EXPECT_EQ(input.pointerDown("apply").status, Status::disabled);
    EXPECT_EQ(input.pointerUp("apply").status, Status::disabled);
    EXPECT_EQ(apply.get()->invoke().status, Status::disabled);
}
}
