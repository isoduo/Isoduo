#pragma once
#include "core_types.hpp"
#include <algorithm>

namespace isoduo::detail {
class ComponentStore {
public:
    explicit ComponentStore(std::vector<Component> records) : records_(std::move(records)) {}

    std::size_t size() const { return records_.size(); }
    void insert(Component component) { records_.push_back(std::move(component)); }
    void retire(std::string_view id) {
        std::erase_if(records_, [&](const Component& component) { return component.id == id; });
    }

    Component* find(std::string_view id) {
        return const_cast<Component*>(std::as_const(*this).find(id));
    }
    const Component* find(std::string_view id) const {
        const auto found = std::find_if(records_.begin(), records_.end(),
                                        [&](const Component& component) { return component.id == id; });
        return found == records_.end() ? nullptr : &*found;
    }

    // For framework-only readers. Collect owned values here before calling application code.
    template<class Read> void readInOrder(Read read) const {
        for (const auto& record : records_) read(record);
    }

private:
    std::vector<Component> records_;
};
}
