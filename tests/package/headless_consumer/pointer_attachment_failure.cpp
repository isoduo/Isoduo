#include <isoduo/testing.hpp>

#include <cstdio>
#include <cstdlib>
#include <new>
#include <string_view>
#include <utility>

namespace {
thread_local bool rejectNextAllocation = false;
}

void* operator new(std::size_t bytes) {
    if (std::exchange(rejectNextAllocation, false)) throw std::bad_alloc{};
    if (auto* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {
using namespace isoduo;

class Measure final : public TextMeasure {
    TextRun measureText(std::u16string_view, int) override { return {}; }
    int measureLineHeight(int pixels) override { return pixels; }
};

void require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(EXIT_FAILURE);
}
}

int main(int argc, char** argv) {
    require(argc == 2, "Expected an ownership mode");
    const bool borrowed = std::string_view(argv[1]) == "borrowed";
    auto app = Ui::create();
    auto other = Ui::create();
    require(app && other, "Could not create UIs");
    auto session = borrowed ? TestingSession::borrow(**app.get()) : TestingSession::create();
    require(bool(session), "Could not create a testing session");
    auto& testing = **session.get();
    auto current = testing.ui();
    require(bool(current), "Could not access the session UI");
    auto& ui = **current.get();
    require(!ui.stopReason(), "Session UI already stopped");

    Measure measure;
    const auto& appearance = webAppearance();
    bool pageCalled = false;
    std::function<layout::Node()> page = [&] {
        pageCalled = true;
        return layout::Node{};
    };
    rejectNextAllocation = true;
    Result result;
    try {
        result = testing.setPointerPage(appearance, measure, std::move(page), 480, 320, 1.f);
    } catch (...) {
        rejectNextAllocation = false;
        require(false, "Pointer attachment let an exception escape");
    }
    require(!std::exchange(rejectNextAllocation, false), "Allocation failure was not injected");
    require(!pageCalled, "Pointer attachment executed the page");
    require(result.status == Status::failed, "Pointer attachment did not report failure");

    auto firstStop = ui.stopReason();
    require(firstStop && firstStop->kind == StopReasonKind::internalError,
            "Pointer attachment did not record an internal UI stop");
    require(testing.ui().status == Status::failed, "Session still admits access to its UI");
    require(ui.addButton({.id = "next"}).status == Status::failed, "Stopped UI still admits changes");
    require(ui.stopReason() == firstStop, "Stopped UI lost its first stop reason");
    require(bool((*other.get())->addButton({.id = "unrelated"})), "Unrelated UI rejected a change");
}
