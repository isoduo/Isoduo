#include "host_session.hpp"
#include <exception>
#include <optional>
#include <vector>

namespace isoduo::detail {
namespace {
struct ArrangingScope {
    bool& flag;
    explicit ArrangingScope(bool& active) : flag(active) { flag = true; }
    ~ArrangingScope() { flag = false; }
};
}

void HostSession::arrange(std::string_view reveal) {
    if (ui_.stopReason()) return;
    const ArrangingScope scope(arranging_);
    layoutDirty_ = false;
    geometry_ = window_.geometry();
    auto next = buildFrame(geometry_, reveal);
    if (ui_.stopReason()) return;
    if (next.result) {
        frame_ = std::move(next);
    } else if (next.result.status == Status::invalidValue) {
        // Keep the previous geometry. Retired instances can no longer be painted or hit.
        const auto retired = [this](const auto& entry) { return claim_.state().retiredComponent(entry.component); };
        std::erase_if(frame_.items, retired);
        std::erase_if(frame_.overlays, retired);
        std::erase_if(frame_.regions, retired);
    }
}

Frame HostSession::arrangePage(const ClientGeometry& geometry, std::string_view reveal) {
    const ArrangingScope scope(arranging_);
    return buildFrame(geometry, reveal);
}

Frame HostSession::buildFrame(const ClientGeometry& geometry, std::string_view reveal) {
    if (ui_.stopReason()) return {};
    std::optional<layout::Node> root;
    try {
        root.emplace(page_());
    } catch (...) {
        claim_.stop("page", std::current_exception());
        return {};
    }
    if (ui_.stopReason()) return {};
    return isoduo::arrange(*root, ui_, appearance_, measure_, geometry.width, geometry.height, geometry.scale,
                           scroll_, reveal);
}

bool HostSession::layoutNeeded() const { return layoutDirty_ || geometry_ != window_.geometry(); }
}
