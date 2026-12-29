#pragma once

#include "component_context.hpp"

namespace isoduo::detail {
// The current installation is owned by the component. A read may outlive that
// installation, and a notification retained by the application owns neither.
template <class T> class ReadConnection {
public:
    ReadConnection() = default;
    ReadConnection(const ReadConnection&) = delete;
    ReadConnection& operator=(const ReadConnection&) = delete;

    struct ReadResult {
        std::optional<T> value;
        bool current = false;
    };

    ReadResult read(const ComponentRead& component, std::string_view where) const {
        const auto running = installed_;
        if (!running) return {};
        auto value = component.readSource(running->reader, where);
        return {std::move(value), running->current};
    }

    Result replace(ComponentWrite& component, Source<T> source, std::string_view bareUnsubscribeSite) {
        auto next = std::make_shared<Installation>(std::move(source.read));
        if (!source.subscribe) {
            auto previous = std::exchange(disconnect_, {});
            install(std::move(next));
            return component.unsubscribe(std::move(previous), bareUnsubscribeSite);
        }
        auto notify = component.sourceNotification([installation = std::weak_ptr<Installation>(next)] {
            const auto held = installation.lock();
            return held && held->current;
        });
        return component.replaceSubscription(disconnect_,
            [&] { return source.subscribe(std::move(notify)); },
            [&] { install(std::move(next)); });
    }

    // The component lifecycle invokes this at its existing cleanup boundary.
    void unsubscribe() {
        auto retired = std::exchange(installed_, {});
        if (retired) retired->current = false;
        if (auto disconnect = std::exchange(disconnect_, {})) disconnect();
    }

private:
    struct Installation {
        explicit Installation(std::function<T()> read) : reader(std::move(read)) {}
        InstalledRead<T> reader;
        bool current = false;
    };

    void install(std::shared_ptr<Installation> next) {
        if (installed_) installed_->current = false;
        if (next) next->current = true;
        installed_ = std::move(next);
    }

    std::shared_ptr<Installation> installed_;
    std::function<void()> disconnect_;
};
}
