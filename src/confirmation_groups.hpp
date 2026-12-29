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

    void add(const Id& button, Members members) {
        groups_.emplace(button, std::move(members));
    }

    const Members* members(std::string_view button) const {
        const auto group = groups_.find(button);
        return group == groups_.end() ? nullptr : &group->second;
    }

    bool owns(std::string_view button) const { return groups_.contains(button); }
    std::size_t size() const { return groups_.size(); }

    void removeButton(const Id& button) { groups_.erase(button); }

    std::optional<Id> removeField(const Id& field) {
        for (auto group = groups_.begin(); group != groups_.end(); ++group) {
            auto& members = group->second;
            if (!std::erase_if(members, [&](const auto& member) { return member.id == field; }))
                continue;
            if (!members.empty()) return std::nullopt;
            auto dissolved = groups_.extract(group);
            return std::move(dissolved.key());
        }
        return std::nullopt;
    }

private:
    std::map<Id, Members, std::less<>> groups_;
};

}  // namespace isoduo::detail
