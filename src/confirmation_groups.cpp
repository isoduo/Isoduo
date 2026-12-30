#include "confirmation_groups.hpp"

namespace isoduo::detail {
struct TextFieldState;

namespace {
template <class T> constexpr bool complete = requires { sizeof(T); };
static_assert(!complete<UiState>, "Confirmation groups must not see private UI state");
static_assert(!complete<TextFieldState>, "Confirmation groups must not see concrete text field state");
}  // namespace

std::optional<Id> ConfirmationGroups::removeField(const Id& field) {
    for (auto group = groups_.begin(); group != groups_.end(); ++group) {
        auto& members = group->second.members;
        if (!std::erase_if(members, [&](const auto& member) { return member.id == field; }))
            continue;
        if (!members.empty()) return std::nullopt;
        auto dissolved = groups_.extract(group);
        return std::move(dissolved.key());
    }
    return std::nullopt;
}

}  // namespace isoduo::detail
