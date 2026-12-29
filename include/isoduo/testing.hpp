#pragma once
#include <isoduo/semantics.hpp>
#include <isoduo/layout.hpp>
#include <functional>
#include <thread>

namespace isoduo {
enum class PointerEvent { move, press, release, cancel };

struct PointerReport {
    Result result;
    std::optional<NodeRef> hit;
    bool captured = false;
    std::optional<NodeRef> requested;
    explicit operator bool() const { return bool(result); }
};

// Use and destroy a session on its UI thread. A Ui pointer is valid only while
// the Ui and the session are alive. Query again after operations that can stop
// the UI. Sessions do not create a native window or run an event loop.
class TestingSession {
public:
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> create() noexcept;
    // The application retains ownership. Destroying the session detaches it.
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> borrow(Ui& ui) noexcept;

    ~TestingSession();
    TestingSession(const TestingSession&) = delete;
    TestingSession& operator=(const TestingSession&) = delete;

    // Reports wrongThread, notFound for an expired borrow, or failed for a stopped UI.
    [[nodiscard]] Query<Ui*> ui() const noexcept;

    [[nodiscard]] Query<NodeSnapshot> node(const NodeRef& ref) const;
    // Exact semantic name and role filters, combined when both are supplied.
    // Visits all nodes in depth-first semantic child order, including hidden nodes.
    [[nodiscard]] Query<std::vector<NodeSnapshot>> findAll(
        std::optional<Role> role = {}, std::optional<std::u16string_view> name = {}) const;
    // Reports notFound for zero matches and invalidValue for multiple matches.
    [[nodiscard]] Query<NodeSnapshot> findOne(
        std::optional<Role> role = {}, std::optional<std::u16string_view> name = {}) const;
    // Use a snapshot obtained from this UI. Removed or replaced instances report notFound.
    [[nodiscard]] Result perform(const NodeSnapshot& target, Verb verb, Argument argument = {}) const;

    // Claims the UI for in-process input. Appearance and measurement must outlive
    // the session. The page function supplies current layout for each input.
    [[nodiscard]] Result setPointerPage(const Appearance& appearance, TextMeasure& measure,
                                        std::function<layout::Node()> page, int width, int height, float scale = 1.f);
    // Coordinates and viewport dimensions are physical client pixels.
    [[nodiscard]] PointerReport pointer(PointerEvent event, int x = 0, int y = 0);
    // Wheel amount follows host convention: positive scrolls toward the start.
    [[nodiscard]] PointerReport scroll(int x, int y, int amount, bool horizontal = false);
    // Targeted gestures use the current visible bounds of this snapshot's instance.
    // A covered target reports the component at that point and refuses the gesture.
    [[nodiscard]] PointerReport click(const NodeSnapshot& target);
    [[nodiscard]] PointerReport doubleClick(const NodeSnapshot& target);

private:
    TestingSession(Ui& ui, std::weak_ptr<void> lifetime) noexcept;

    std::unique_ptr<Ui> owned_;
    Ui* ui_;
    std::weak_ptr<void> lifetime_;
    std::thread::id owner_;
    struct PointerState;
    std::unique_ptr<PointerState> pointer_;
};
}
