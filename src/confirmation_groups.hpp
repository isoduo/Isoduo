#pragma once

#include "core_types.hpp"
#include "isoduo/core.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

namespace isoduo::detail {

struct ConfirmationMember {
    Id id;
    ConfirmField field;
};

class ConfirmationGroups {
public:
    using Members = std::vector<ConfirmationMember>;

    void add(const Id& id, const ButtonHandle& owner, Members members) {
        groups_.emplace(id, Group{owner, std::move(members)});
    }

    const Members* membersFor(const Id& id, const ButtonHandle& owner) const {
        const auto group = groups_.find(id);
        if (group == groups_.end() || group->second.owner != owner) return nullptr;
        return &group->second.members;
    }

    bool owns(std::string_view button) const { return groups_.contains(button); }

    bool contains(std::string_view button, std::string_view field) const {
        const auto group = groups_.find(button);
        return group != groups_.end() && std::ranges::any_of(group->second.members,
            [&](const auto& member) { return member.id == field; });
    }

    bool hasMember(std::string_view field) const {
        return std::ranges::any_of(groups_, [&](const auto& entry) {
            return std::ranges::any_of(entry.second.members,
                [&](const auto& member) { return member.id == field; });
        });
    }

    std::size_t size() const { return groups_.size(); }

    void removeButton(const Id& button) { groups_.erase(button); }

    std::optional<Id> removeField(const Id& field) {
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

private:
    struct Group {
        ButtonHandle owner;
        Members members;
    };

    std::map<Id, Group, std::less<>> groups_;
};

}  // namespace isoduo::detail
