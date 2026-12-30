#pragma once
#include <isoduo/testing.hpp>
#include <gtest/gtest.h>

namespace isoduo::testing {
namespace detail {
inline const char* statusName(Status status) {
    switch (status) {
    case Status::ok: return "ok";
    case Status::notFound: return "notFound";
    case Status::disabled: return "disabled";
    case Status::readOnly: return "readOnly";
    case Status::blockedByModal: return "blockedByModal";
    case Status::busy: return "busy";
    case Status::invalidValue: return "invalidValue";
    case Status::wrongThread: return "wrongThread";
    case Status::failed: return "failed";
    case Status::notSupported: return "notSupported";
    case Status::emptyHistory: return "emptyHistory";
    case Status::hidden: return "hidden";
    case Status::rendererFailed: return "rendererFailed";
    }
    return "unknown";
}

template<class Member, class Expected>
::testing::AssertionResult matchState(const Query<NodeSnapshot>& query, const std::string& target,
                                      Member member, const char* property, const Expected& expected,
                                      bool equal = true) {
    const auto* node = query.get();
    if (node && ((node->*member == expected) == equal)) {
        return ::testing::AssertionSuccess();
    }

    auto failure = ::testing::AssertionFailure();
    failure << "target " << target
            << ": status " << statusName(query.status) << ", " << property << " actual ";
    if (node) {
        failure << ::testing::PrintToString(node->*member);
    } else {
        failure << "unavailable";
    }
    failure << ", expected ";
    if (!equal) failure << "anything except ";
    return failure << ::testing::PrintToString(expected);
}

inline ::testing::AssertionResult matchString(const TestingSession& session, const NodeRef& ref,
                                             std::u16string NodeSnapshot::* member, const char* property,
                                             std::u16string_view expected, bool equal) {
    auto target = ::testing::PrintToString(ref.id);
    if (ref.item) target += " item " + ::testing::PrintToString(ref.item->id);
    return matchState(session.node(ref), target, member, property, std::u16string(expected), equal);
}
}

// Match text and name by node reference, and state by unique exact name.
// Pass the result to EXPECT_TRUE or ASSERT_TRUE to choose the failure severity.

// The text is the node's value: what a text field holds, what a label shows or what a
// dropdown has selected. A button has none; use hasName for its caption.
inline ::testing::AssertionResult hasText(const TestingSession& session, const NodeRef& ref,
                                         std::u16string_view expected, bool equal = true) {
    return detail::matchString(session, ref, &NodeSnapshot::value, "text", expected, equal);
}

// The name is the node's semantic name, normally its caption or the text that labels it.
inline ::testing::AssertionResult hasName(const TestingSession& session, const NodeRef& ref,
                                         std::u16string_view expected, bool equal = true) {
    return detail::matchString(session, ref, &NodeSnapshot::name, "name", expected, equal);
}

inline ::testing::AssertionResult isVisible(const TestingSession& session, std::u16string_view name,
                                           bool expected = true) {
    return detail::matchState(session.findOne({}, name), ::testing::PrintToString(std::u16string(name)),
                              &NodeSnapshot::visible, "visible", expected);
}

inline ::testing::AssertionResult isEnabled(const TestingSession& session, std::u16string_view name,
                                           bool expected = true) {
    return detail::matchState(session.findOne({}, name), ::testing::PrintToString(std::u16string(name)),
                              &NodeSnapshot::enabled, "enabled", expected);
}
}
