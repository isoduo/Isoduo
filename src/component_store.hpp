#pragma once
#include "core_types.hpp"
#include <algorithm>
#include <iterator>
#include <map>
#include <stdexcept>

namespace isoduo::detail {
class ComponentStore {
public:
    struct Record : Component {
        Record(Component component, std::shared_ptr<InstanceState> state)
            : Component(std::move(component)), state(std::move(state)) {}
        std::shared_ptr<void> lifetime = std::make_shared<int>(0);
        std::shared_ptr<InstanceState> state;
    };

    explicit ComponentStore(std::vector<Component> records) {
        declarationOrder_.reserve(records.size());
        for (auto& component : records) insert(std::move(component));
    }
    ComponentStore(const ComponentStore&) = delete;
    ComponentStore& operator=(const ComponentStore&) = delete;

    std::size_t size() const { return records_.size(); }
    void insert(Component component, std::shared_ptr<InstanceState> state = {}) {
        // Once the map insertion succeeds, recording its address cannot allocate.
        if (declarationOrder_.size() == declarationOrder_.capacity())
            declarationOrder_.reserve(declarationOrder_.size() + std::max<std::size_t>(declarationOrder_.size(), 1));
        Id id = component.id;
        auto [entry, inserted] = records_.try_emplace(std::move(id), std::move(component), std::move(state));
        if (!inserted) throw std::invalid_argument("Component IDs must be nonempty and unique");
        declarationOrder_.push_back(&entry->second);
    }
    void retire(std::string_view id) {
        const auto entry = records_.find(id);
        if (entry == records_.end()) return;
        if (nextTeardown_ == &entry->second) advanceTeardown(std::next(entry));
        std::erase(declarationOrder_, &entry->second);
        records_.extract(entry);
    }

    void expireLifetimes() noexcept {
        for (auto& entry : records_) entry.second.lifetime.reset();
        advanceTeardown(records_.begin());
    }
    std::shared_ptr<InstanceState> nextTeardownState() {
        if (!nextTeardown_) return {};
        auto state = nextTeardown_->state;
        advanceTeardown(records_.upper_bound(nextTeardown_->id));
        return state;
    }

    Record* find(std::string_view id) {
        const auto found = records_.find(id);
        return found == records_.end() ? nullptr : &found->second;
    }
    const Record* find(std::string_view id) const {
        const auto found = records_.find(id);
        return found == records_.end() ? nullptr : &found->second;
    }

    bool matches(std::string_view id, const std::weak_ptr<void>& lifetime) const {
        if (lifetime.expired()) return false;
        const auto* record = find(id);
        return record && !lifetime.owner_before(record->lifetime) && !record->lifetime.owner_before(lifetime);
    }

    // For framework-only readers. Collect owned values here before calling application code.
    template<class Read> void readInOrder(Read read) const {
        for (const auto* record : declarationOrder_) read(*record);
    }
    template<class Read> void readById(Read read) const {
        for (const auto& [id, record] : records_) read(id, record);
    }
    template<class Visit> void visitById(Visit visit) {
        for (auto& [id, record] : records_) visit(id, record);
    }
    template<class Predicate> bool anyById(Predicate predicate) const {
        return std::any_of(records_.begin(), records_.end(), [&](const auto& entry) {
            return predicate(entry.first, entry.second);
        });
    }

private:
    using Records = std::map<Id, Record, std::less<>>;
    void advanceTeardown(Records::iterator first) noexcept {
        const auto next = std::find_if(first, records_.end(), [](const auto& entry) {
            return !entry.second.lifetime && entry.second.state;
        });
        nextTeardown_ = next == records_.end() ? nullptr : &next->second;
    }

    Records records_;
    std::vector<Record*> declarationOrder_;
    // Uses stable records to keep ID order during allocation-free teardown.
    // Retirement advances the cursor before destroying its record.
    Record* nextTeardown_ = nullptr;
};
}
