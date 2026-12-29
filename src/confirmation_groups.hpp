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

    // The callback can change live membership while this batch is in flight.
    struct Submission {
        Members members;
        std::vector<ConfirmFieldChange> changes;

        template <class Accept, class SetError, class FocusError>
        void complete(const ConfirmationResult& outcome, Accept accept, SetError setError, FocusError focusError) const {
            if (outcome.result) {
                for (std::size_t i = 0; i < members.size(); ++i) accept(members[i], changes[i]);
                return;
            }

            auto first = members.end();
            for (const auto& error : outcome.errors) {
                const auto member = std::ranges::find(members, error.field, &ConfirmationMember::field);
                if (member == members.end()) continue;
                setError(member->id, error.message);
                if (!error.message.empty() && member < first) first = member;
            }
            if (first != members.end()) focusError(first->id);
        }
    };

    void add(const Id& id, const ButtonHandle& owner, Members members) {
        groups_.emplace(id, Group{owner, std::move(members)});
    }

    template <class Prepare>
    Submission snapshot(const Id& id, const ButtonHandle& owner, Prepare prepare) const {
        Submission batch;
        const auto group = groups_.find(id);
        if (group == groups_.end() || group->second.owner != owner) return batch;
        batch.members.reserve(group->second.members.size());
        batch.changes.reserve(group->second.members.size());
        for (const auto& member : group->second.members) {
            if (auto change = prepare(member)) {
                batch.members.push_back(member);
                batch.changes.push_back(std::move(*change));
            }
        }
        return batch;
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
