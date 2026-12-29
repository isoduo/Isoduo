#pragma once
#include <isoduo/core.hpp>
#include <cstddef>
#include <filesystem>
#include <thread>

namespace isoduo {
namespace layout { struct Node; }
class Appearance;

struct CpuSceneConfig {
    // Physical pixels, with scale expressed as physical pixels per DIP.
    int width;
    int height;
    float scale;
    std::filesystem::path font;
};

struct CpuPngComparison {
    bool matches;
    bool dimensionsMatch;
    std::size_t differentPixels;
};

// Use and destroy a session on its UI thread. A Ui pointer is valid only while
// the Ui and the session are alive. Query again after operations that can stop
// the UI. Sessions do not install a host or run an event loop.
class TestingSession {
public:
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> create() noexcept;
    // The application retains ownership. Destroying the session detaches it.
    [[nodiscard]] static Query<std::unique_ptr<TestingSession>> borrow(Ui& ui) noexcept;

    ~TestingSession() = default;
    TestingSession(const TestingSession&) = delete;
    TestingSession& operator=(const TestingSession&) = delete;

    // Reports wrongThread, notFound for an expired borrow, or failed for a stopped UI.
    [[nodiscard]] Query<Ui*> ui() const noexcept;

    // Renders with one explicit font file and no system font fallback. Comparison
    // is exact for every channel, including text, focus and other small details.
    // On mismatch, writes expected.png, actual.png and difference.png to a new
    // directory. Missing references return notFound; invalid PNGs return failed.
    [[nodiscard]] Query<CpuPngComparison> compareCpuPng(
        const layout::Node& root, const Appearance& appearance, const CpuSceneConfig& config,
        const std::filesystem::path& reference, const std::filesystem::path& differences) const noexcept;

    // Writes a candidate in a new directory for review and explicit promotion.
    [[nodiscard]] Result writeCpuPngCandidate(
        const layout::Node& root, const Appearance& appearance, const CpuSceneConfig& config,
        const std::filesystem::path& destination) const noexcept;

private:
    TestingSession(Ui& ui, std::weak_ptr<void> lifetime) noexcept;

    std::unique_ptr<Ui> owned_;
    Ui* ui_;
    std::weak_ptr<void> lifetime_;
    std::thread::id owner_;
};
}
