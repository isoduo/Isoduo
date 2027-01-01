#include "core_internal.hpp"
#include "component_type.hpp"
#include <algorithm>
#include <cmath>
#include <thread>
#include <tuple>

// Frame's hit testing, text selection and scrolling: what the host asks of a frame it arranged. Core code, not layout:
// it reads and writes the UI environment (scroll state, selection, popups).
namespace isoduo {
namespace {
template<class Hit>
const Placement* findHit(const Frame& frame, Hit&& hit) {
    for (auto it = frame.overlays.rbegin(); it != frame.overlays.rend(); ++it)
        if (!it->tooltip && !it->menu && hit(*it)) return &*it;
    if (frame.modal) return nullptr;
    for (auto it = frame.items.rbegin(); it != frame.items.rend(); ++it)
        if (hit(*it)) return &*it;
    return nullptr;
}
detail::TextHit textHit(const Placement& p, int x, int y) noexcept {
    if (!p.multiline) return {p.run.hit(static_cast<float>(double(x) - p.bounds.x - p.textField.editor.x) - p.shift + p.offset), false};
    auto [offset, upstream] = p.view.hitInLine(p.view.lineAt(y), static_cast<float>(double(x) - p.view.text.x));
    return {offset, upstream};
}
}
const Placement* detail::hitPlacement(const Frame& frame, int x, int y) {
    const auto* owner = UiState::frameOwner(frame);
    return findHit(frame, [&](const Placement& p) {
        return (!owner || !owner->retiredComponent(p.component)) && componentType(p.kind).hit(p, x, y);
    });
}
Query<const Placement*> Frame::hit(int x, int y) const noexcept {
    auto* owner = detail::UiState::frameOwner(*this);
    return detail::publicOperation(owner, [&]() -> Query<const Placement*> {
        if (!result) return {result.status, result.message, {}};
        bool invalid = false;
        const auto* placement = findHit(*this, [&](const Placement& p) {
            if (owner && owner->retiredComponent(p.component)) return false;
            if (const auto* type = detail::findComponentType(p.kind)) return type->hit(p, x, y);
            return invalid = true;
        });
        if (invalid) {
            if (owner) {
                auto error = owner->rejectUsage("Frame::hit", u"Unknown component type in placement", placement->id);
                return {error.status, std::move(error.message), {}};
            }
            detail::outputStandaloneUsage("Isoduo usageError Frame::hit: Unknown component type in placement\n");
            return {Status::invalidValue, {}, {}};
        }
        if (!placement) return {Status::notFound, {}, {}};
        return {Status::ok, {}, placement};
    });
}
detail::TextHit detail::placementTextHit(const Frame& frame, std::string_view id, int x, int y) {
    const auto* p = detail::findPlacement(frame, id);
    return p && componentType(p->kind).selectsText() ? textHit(*p, x, y) : TextHit{};
}
unsigned detail::placementTextCell(const Frame& frame, std::string_view id, int x, int y) {
    const auto* p = detail::findPlacement(frame, id);
    if (!p || !componentType(p->kind).selectsText()) return 0;
    if (!p->multiline) return p->run.cell(static_cast<float>(x - p->bounds.x - p->textField.editor.x) - p->shift + p->offset);
    return p->view.cellInLine(p->view.lineAt(y), static_cast<float>(x - p->view.text.x));
}
unsigned detail::placementTextOffset(const Frame& frame, std::string_view id, int x) {
    const auto* p = detail::findPlacement(frame, id);
    if (!p || !componentType(p->kind).selectsText()) return 0;
    if (p->multiline) return placementTextHit(frame, id, x, p->view.text.y).offset;
    return p->run.hit(static_cast<float>(x - p->bounds.x - p->textField.editor.x) - p->shift + p->offset);
}
unsigned Frame::textOffset(const TextFieldHandle& handle, int x) const noexcept {
    const auto* p = find(handle);
    return p ? textHit(*p, x, p->view.text.y).offset : 0;
}
unsigned Frame::textOffset(const TextFieldHandle& handle, int x, int y) const noexcept {
    const auto* p = find(handle);
    return p ? textHit(*p, x, y).offset : 0;
}
namespace {
template<class Apply>
Query<bool> frameInput(const Frame& frame, detail::UiState& owner, bool ownsFrame, Apply&& apply,
                       std::source_location site = std::source_location::current()) noexcept {
    return detail::publicOperation(&owner, [&]() -> Query<bool> {
        if (auto access = owner.creationAccess(); !access) return {access.status, std::move(access.message), {}};
        if (!frame.result) return {frame.result.status, frame.result.message, {}};
        if (!ownsFrame) return {Status::ok, {}, false};
        return apply();
    }, site);
}

// `requested` answers the offset asked for, from the offset the region is at: a wheel moves from wherever that is once
// the application's reads have run.
template<class Requested>
Query<bool> scrollRegion(const Frame& frame, detail::UiState& owner, const ScrollRegion& region, Requested requested) {
    if (!region.state || owner.retiredComponent(region.component)) return {Status::ok, {}, false};
    if (region.maximum < 0) {
        auto error = owner.rejectUsage("Frame::scrollTo", u"Scroll maximum must be nonnegative");
        return {error.status, std::move(error.message), {}};
    }
    const auto popup = std::find_if(frame.overlays.begin(), frame.overlays.end(), [&](const Placement& p) {
        return p.dropdownPanel && p.component == region.component;
    });
    const bool popupScroll = popup != frame.overlays.end();
    const auto popupRevision = owner.popupRevision();
    const auto dialogOpening = owner.dialogRevision();
    const auto admits = [&] {
        if (owner.stopped() || owner.retiredComponent(region.component)) return false;
        if (popupScroll && (!owner.popupOpen(popup->id) || owner.popupRevision() != popupRevision)) return false;
        // An open dialog blocks the page behind it, but scrolls its own content, until it is opened again.
        return popupScroll || (region.modalContent ? owner.dialogRevision() == dialogOpening : !frame.modal && !owner.modal());
    };
    // The state may belong to the component: it is read only while the region is admitted.
    const auto target = [&] {
        return static_cast<int>(std::clamp<std::int64_t>(requested(region.state->offset), 0, region.maximum));
    };
    if (!admits() || target() == region.state->offset) return {Status::ok, {}, false};
    // The capture runs application reads, which may remove the component and its state: ask again before using either.
    detail::UiState::OperationScope operation(&owner, true);
    if (!operation.beginRechecked([&] { return admits() ? Result{} : Result{Status::notFound}; }))
        return {Status::ok, {}, false};
    auto& state = *region.state;
    const int next = target();
    if (next == state.offset) return {Status::ok, {}, false};
    if (!region.textField.empty()) {
        // A text field's scrollbar moves by whole lines, at least one per request.
        const int step = std::max(1, region.step);
        auto lines = (std::int64_t(next) + step / 2) / step;
        if (lines == state.offset / step) lines += next > state.offset ? 1 : -1;
        const auto line = static_cast<unsigned>(std::clamp<std::int64_t>(lines, 0, region.maximum / step));
        if (!owner.scrollLinesTo(region.textField, line)) return {Status::ok, {}, false};
        owner.scrolled();
        return {Status::ok, {}, true};
    }
    state.offset = next;
    if (popupScroll) owner.popupScrolled();
    else owner.scrolled();
    return {Status::ok, {}, true};
}

Query<bool> scrollRegions(const Frame& frame, detail::UiState& owner, int x, int y, int delta, bool horizontalOnly) {
    const bool blocked = frame.modal || owner.modal();
    for (auto it = frame.regions.rbegin(); it != frame.regions.rend(); ++it) {
        if (!it->clip.contains(x, y) || (blocked && !it->modalContent) || (horizontalOnly && !it->horizontal)) continue;
        if (owner.retiredComponent(it->component)) break;
        if (!it->state) continue;
        auto moved = scrollRegion(frame, owner, *it, [delta](int offset) { return std::int64_t(offset) - delta; });
        if (!moved || *moved.get()) return moved;
        if (owner.retiredComponent(it->component)) break;  // removed by a read: the wheel does not pass behind it
    }
    return {Status::ok, {}, false};
}
}
Query<bool> Frame::scrollTo(Ui& ui, ScrollState& state, int requestedOffset) const noexcept {
    auto region = std::find_if(regions.begin(), regions.end(), [&](const ScrollRegion& r) { return r.state == &state; });
    if (region != regions.end()) return scrollTo(ui, *region, requestedOffset);
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [] { return Query<bool>{Status::ok, {}, false}; });
}
Query<bool> Frame::scrollTo(Ui& ui, const ScrollRegion& region, int requestedOffset) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&]() -> Query<bool> {
        if (std::none_of(regions.begin(), regions.end(), [&](const ScrollRegion& r) { return &r == &region; }))
            return {Status::ok, {}, false};
        return scrollRegion(*this, owner, region, [requestedOffset](int) { return std::int64_t(requestedOffset); });
    });
}
Query<bool> Frame::wheel(Ui& ui, int x, int y, int delta, bool sidewaysOnly) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&]() -> Query<bool> {
        // An open context menu owns the wheel: it scrolls itself and never the page behind it.
        if (const auto* menu = menuPanel()) {
            if (owner.retiredComponent(menu->component)) return {Status::ok, {}, false};
            const auto* state = owner.menuScroll();
            if (!state || !menu->bounds.contains(x, y)) return {Status::ok, {}, false};
            if (menu->menuMaximum < 0) {
                auto error = owner.rejectUsage("Frame::wheel", u"Menu scroll maximum must be nonnegative");
                return {error.status, std::move(error.message), {}};
            }
            const int maximum = menu->menuMaximum;
            const auto target = [&](int offset) {
                return static_cast<int>(std::clamp<std::int64_t>(std::int64_t(offset) - delta, 0, maximum));
            };
            if (target(state->offset) == state->offset) return {Status::ok, {}, false};
            // A read during the capture may close this menu, or open another in its place.
            const auto revision = owner.menuRevision();
            detail::UiState::OperationScope operation(&owner, true);
            if (!operation.beginRechecked([&] {
                    return !owner.stopped() && owner.menuRevision() == revision ? Result{} : Result{Status::notFound};
                })) return {Status::ok, {}, false};
            auto& scroll = *owner.menuScroll();
            const int next = target(scroll.offset);
            if (next == scroll.offset) return {Status::ok, {}, false};
            scroll.offset = next;
            owner.popupScrolled();
            return {Status::ok, {}, true};
        }
        // A popup owns its own wheel input; it must not scroll the background beneath it.
        for (auto it = overlays.rbegin(); it != overlays.rend() && !sidewaysOnly; ++it) {
            if (!it->dropdownPanel || it->tooltip || !it->bounds.contains(x, y) || !it->clip.contains(x, y)) continue;
            if (owner.retiredComponent(it->component)) return {Status::ok, {}, false};
            const auto* type = detail::findComponentType(it->kind);
            if (!type) {
                auto error = owner.rejectUsage("Frame::wheel", u"Unknown component type in popup placement", it->id);
                return {error.status, std::move(error.message), {}};
            }
            if (!type->opensPopup()) return {Status::ok, {}, false};
            if (!owner.popupOpen(it->id)) continue;  // the frame can outlive a dismissed panel
            auto region = std::find_if(regions.begin(), regions.end(), [&](const ScrollRegion& r) {
                return owner.ownsPopupScroll(*it, r);
            });
            if (region == regions.end()) return {Status::ok, {}, false};
            return scrollRegion(*this, owner, *region, [delta](int offset) { return std::int64_t(offset) - delta; });
        }
        return scrollRegions(*this, owner, x, y, delta, sidewaysOnly);
    });
}
Query<bool> Frame::hwheel(Ui& ui, int x, int y, int delta) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&] {
        return scrollRegions(*this, owner, x, y, delta, true);
    });
}
Query<bool> Frame::selectTo(Ui& ui, const TextFieldHandle& handle, int x, int y) const noexcept {
    auto& owner = detail::access(ui);
    return frameInput(*this, owner, ownerState_ == &owner && !ownerLifetime_.expired(), [&]() -> Query<bool> {
        const auto* p = find(handle);
        if (!p || owner.retiredComponent(p->component)) return {Status::ok, {}, false};
        const Id id = p->id;
        const auto target = p->component;
        const auto* component = owner.find(id);
        if (!component) return {Status::ok, {}, false};
        const auto identity = owner.layoutIdentity(*component);
        const auto admit = [&]() -> Result {
            if (auto access = owner.available(id); !access) return access;
            if (owner.retiredComponent(target)) return {Status::notFound, std::u16string(detail::UiState::componentGone)};
            return {};
        };
        if (auto access = admit(); !access) return {access.status, std::move(access.message), {}};

        // The capture runs application reads, which may scroll the field or arrange this frame anew: ask where the
        // field is only after them.
        detail::UiState::OperationScope operation(&owner, true);
        if (auto access = operation.beginRechecked(admit); !access)
            return {access.status, std::move(access.message), {}};
        p = find(handle);
        if (!p) return {Status::ok, {}, false};
        auto before = owner.pointerSelection(identity);
        if (!before) return {before.status, std::move(before.message), {}};
        if (before.value->composing) return {Status::busy, u"Finish or cancel text composition first", {}};

        detail::TextHit caret;
        unsigned cell;
        std::optional<unsigned> scrollTo;
        std::pair<detail::TextHit, unsigned> scrolledHit{};
        if (!p->multiline) {
            caret = textHit(*p, x, y);
            cell = p->run.cell(static_cast<float>(double(x) - p->bounds.x - p->textField.editor.x) - p->shift + p->offset);
        } else {
            const auto& view = p->view;
            const unsigned count = static_cast<unsigned>(view.lines.size());
            const unsigned first = owner.arrangedFirstLine(id).value_or(view.first);  // the frame may predate the last scroll
            const int top = view.text.y;
            const auto bottom = std::int64_t(top) + view.text.h;
            const float along = static_cast<float>(double(x) - view.text.x);
            const auto hit = [&](unsigned firstLine) -> std::pair<detail::TextHit, unsigned> {
                const unsigned last = count ? std::min(firstLine + std::max(1u, view.visible), count) - 1 : 0;
                const unsigned line = y < top ? firstLine : y >= bottom ? last : view.lineAt(y);
                const auto [offset, upstream] = view.hitInLine(line, along);
                return {{offset, upstream}, view.cellInLine(line, along)};
            };
            std::tie(caret, cell) = hit(first);
            if (y < top && first > 0) scrollTo = first - 1;
            else if (y >= bottom && first + view.visible < count) scrollTo = first + 1;
            if (scrollTo) scrolledHit = hit(*scrollTo);
        }
        const bool scrolled = scrollTo && owner.scrollLinesTo(id, *scrollTo);
        if (scrolled) {
            if (auto access = admit(); !access) return {access.status, std::move(access.message), {}};
            std::tie(caret, cell) = scrolledHit;
        }
        if (auto selected = owner.textPointerDrag(id, caret, cell); !selected)
            return {selected.status, std::move(selected.message), {}};
        if (scrolled) {
            owner.scrolled();
            return {Status::ok, {}, true};
        }
        auto after = owner.pointerSelection(identity);
        if (!after) return {after.status, std::move(after.message), {}};
        return {Status::ok, {}, after.value->selection != before.value->selection ||
            after.value->upstream != before.value->upstream};
    });
}
}
