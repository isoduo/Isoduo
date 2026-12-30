#pragma once

#include "component_store.hpp"
#include <exception>
#include <utility>

namespace isoduo::detail {

class OperationCoordinator {
public:
    explicit OperationCoordinator(const ComponentStore& components) : components_(components) {}

    bool pending(std::string_view id) const {
        return retiring_ == id || std::find(removals_.begin(), removals_.end(), id) != removals_.end();
    }

    Status admission(std::string_view id, bool stopped, const std::weak_ptr<void>& lifetime) const {
        if (stopped) return Status::failed;
        if (pending(id)) return Status::notFound;
        return components_.matches(id, lifetime) ? Status::ok : Status::notFound;
    }

    Status lookupAdmission(std::string_view id, bool stopped) const {
        if (stopped) return Status::failed;
        return !pending(id) && components_.find(id) ? Status::ok : Status::notFound;
    }

    void requestRemoval(const Id& id) { removals_.push_back(id); }
    std::size_t queuedRemovals() const { return removals_.size(); }

    // The site describes the active scope. Even an unnamed scope must block callbacks.
    class Borrow {
    public:
        Borrow(const OperationCoordinator& coordinator, std::string_view site)
            : coordinator_(coordinator), previous_(std::exchange(coordinator.borrowSite_,
                site.empty() ? std::string_view("unnamed component borrow") : site)) {}
        ~Borrow() { coordinator_.borrowSite_ = previous_; }
        Borrow(const Borrow&) = delete;
        Borrow& operator=(const Borrow&) = delete;

    private:
        const OperationCoordinator& coordinator_;
        std::string_view previous_;
    };

    std::string_view borrowSite() const { return borrowSite_; }

    class Scope {
    public:
        explicit Scope(OperationCoordinator* coordinator) : coordinator_(coordinator) {}
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

        bool canCapture() const { return coordinator_->atSafePoint(); }

        // Capture may finish another outermost operation before this one enters.
        template<class Capture>
        bool enter(bool capture, Capture captureBefore) {
            if (capture) captureBefore();
            ++coordinator_->depth_;
            active_ = true;
            return capture;
        }

        bool active() const { return active_; }

        bool leave() {
            if (!active_) return false;
            --coordinator_->depth_;
            return coordinator_->atSafePoint() && std::uncaught_exceptions() == uncaught_;
        }

    private:
        OperationCoordinator* coordinator_;
        int uncaught_ = std::uncaught_exceptions();
        bool active_ = false;
    };

    template<class Stopped, class Retire, class Invalidate>
    void commitRemovals(Stopped stopped, Retire retire, Invalidate invalidate) {
        while (!removals_.empty() && !stopped() && atSafePoint()) {
            {
                draining_ = true;
                struct Reset {
                    OperationCoordinator& coordinator;
                    ~Reset() {
                        coordinator.retiring_.clear();
                        coordinator.draining_ = false;
                    }
                } reset{*this};
                while (!stopped() && !removals_.empty()) {
                    Id id = std::move(removals_.back());
                    removals_.pop_back();
                    if (!components_.find(id)) continue;
                    retiring_ = id;
                    if (!retire(id)) return;
                    retiring_.clear();
                }
            }
            if (!stopped()) invalidate();
            // Invalidation can reenter and enqueue work.
        }
    }

private:
    friend struct TestProbe;

    bool atSafePoint() const { return depth_ == 0 && !draining_; }

    const ComponentStore& components_;
    std::vector<Id> removals_;
    Id retiring_;
    mutable std::string_view borrowSite_;
    unsigned depth_ = 0;
    bool draining_ = false;
};
}
