#pragma once

#include "component_context.hpp"
#include <stdexcept>

namespace isoduo::detail {
// The current installation is owned by the component. A read may outlive that
// installation, and a notification retained by the application owns neither.
template <class T> class ReadConnection {
    struct Installation;
public:
    ReadConnection() = default;
    ReadConnection(const ReadConnection&) = delete;
    ReadConnection& operator=(const ReadConnection&) = delete;

    explicit operator bool() const { return bool(installed_); }
    std::shared_ptr<const void> installation() const { return installed_; }

    struct ReadResult {
        std::optional<T> value;
        bool current = false;
    };

    // Owns only the reader installation, so running it requires no borrowed component state.
    class Reader {
    public:
        Reader() = default;
        explicit operator bool() const { return bool(installation_); }
        bool matches(const ReadConnection& source) const { return installation_ == source.installed_; }
        ReadResult read(const ComponentRead& component, std::string_view where) const {
            if (!installation_) return {};
            auto value = component.readSource(installation_->reader, where);
            return {std::move(value), installation_->current};
        }
    private:
        friend class ReadConnection;
        explicit Reader(std::shared_ptr<const Installation> installation) : installation_(std::move(installation)) {}
        std::shared_ptr<const Installation> installation_;
    };

    Reader hold() const { return Reader(installed_); }

    ReadResult read(const ComponentRead& component, std::string_view where) const {
        return hold().read(component, where);
    }

    Result replace(ComponentWrite& component, Source<T> source, std::string_view bareUnsubscribeSite,
                   void (*changed)(ComponentWrite&) = nullptr, bool* current = nullptr) {
        auto next = std::make_shared<Installation>(std::move(source.read));
        if (!source.subscribe) {
            auto previous = std::exchange(disconnect_, {});
            install(next);
            auto result = component.unsubscribe(std::move(previous), bareUnsubscribeSite);
            if (current) *current = next->current;
            return result;
        }
        auto result = replaceSubscribed(component, source, next, changed,
            [&](auto& subscribed, auto& previous) -> Result {
                previous = std::exchange(disconnect_, std::move(subscribed));
                install(next);
                return {};
            });
        if (current) *current = next->current;
        return result;
    }

    // An admitted field subscribes and cancels outside its borrow. Only publication needs the original instance.
    template <class Locate>
    static Result replaceScoped(ComponentWrite& component, Source<T> source, std::string_view site,
                                void (*changed)(ComponentWrite&), Locate locate, bool& current) {
        auto next = std::make_shared<Installation>(std::move(source.read));
        auto result = replaceSubscribed(component, source, next, changed,
            [&](auto& subscribed, auto& previous) {
                return component.updateInstance(site, [&](ComponentWrite::Instance& instance) -> Result {
                    auto& connection = locate(instance);
                    previous = std::exchange(connection.disconnect_, std::move(subscribed));
                    connection.install(next);
                    return {};
                });
            });
        current = next->current;
        return result;
    }

    template <class State>
    static Result replaceDisplay(ComponentWrite& component, Source<T> source, std::string_view site,
                                 ReadConnection State::* member) {
        auto next = std::make_shared<Installation>(std::move(source.read));
        std::shared_ptr<Installation> retired;
        const auto publish = [&](std::function<void()>& disconnect, std::function<void()>& previous) {
            return component.completeSourceInstallation(site, [&](ComponentWrite::Instance& instance) -> Result {
                auto* state = instance.template state<State>();
                if (!state) throw std::logic_error("Component has no display state");
                auto& connection = state->*member;
                previous = std::exchange(connection.disconnect_, std::move(disconnect));
                retired = std::move(connection.installed_);
                if (retired) retired->current = false;
                connection.install(next);
                return {};
            });
        };
        if (!source.subscribe) {
            std::function<void()> bare, previous;
            if (auto result = publish(bare, previous); !result) return result;
            return component.unsubscribe(std::move(previous), site);
        }
        return replaceSubscribed(component, source, next, nullptr, publish);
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

    static Result replaceSubscribed(ComponentWrite& component, Source<T>& source,
                                    const std::shared_ptr<Installation>& next, void (*changed)(ComponentWrite&),
                                    const ComponentWrite::PublishSubscription& publish) {
        auto notify = component.sourceNotification([installation = std::weak_ptr<Installation>(next)] {
            const auto held = installation.lock();
            return held && held->current;
        }, changed);
        return component.replaceSubscription([&] { return source.subscribe(std::move(notify)); }, publish);
    }

    void install(std::shared_ptr<Installation> next) {
        if (installed_) installed_->current = false;
        if (next) next->current = true;
        installed_ = std::move(next);
    }

    std::shared_ptr<Installation> installed_;
    std::function<void()> disconnect_;
};
}
