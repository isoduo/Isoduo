// Headless UI operations for comparing component storage revisions. Only this executable
// replaces scalar new. Count requested bytes, including temporary and replaced storage.
#include "check.hpp"
#include "isoduo/semantics.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string_view>
#include <vector>
#ifdef ISODUO_COMPONENT_BENCHMARK
#include "screen_workloads.hpp"
#include <algorithm>
#include <benchmark/benchmark.h>
#endif

namespace {
struct Allocations {
    std::size_t calls = 0;
    std::size_t bytes = 0;
};
[[maybe_unused]] thread_local Allocations allocations;
}

#ifndef ISODUO_WORKLOAD_NO_ALLOCATIONS
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    if (void* memory = std::malloc(bytes ? bytes : 1)) {
        ++allocations.calls;
        allocations.bytes += bytes;
        return memory;
    }
    return nullptr;
}
void* operator new(std::size_t bytes) {
    if (auto* memory = ::operator new(bytes, std::nothrow)) return memory;
    throw std::bad_alloc{};
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { ::operator delete(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { ::operator delete(memory); }
#endif

namespace {
using namespace isoduo;
using test::check;
using test::requireValue;

#ifdef ISODUO_COMPONENT_BENCHMARK
struct Sample {
    std::string_view phase;
    std::size_t completed = 0;
    Allocations allocated;
    double seconds = 0;
};
Sample* activeSample = nullptr;
bool failed = false;
#endif

template<class Work>
void measure(std::size_t size, const char* phase, Work work) {
#ifdef ISODUO_COMPONENT_BENCHMARK
    if (activeSample->phase != phase) {
        work();
        return;
    }
#endif
    using Clock = std::chrono::steady_clock;
    const auto before = allocations;
    const auto start = Clock::now();
    const auto completed = work();
    const auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
    const auto after = allocations;
#ifdef ISODUO_COMPONENT_BENCHMARK
    (void)size;
    activeSample->completed = static_cast<std::size_t>(completed);
    activeSample->allocated = {after.calls - before.calls, after.bytes - before.bytes};
    activeSample->seconds = std::chrono::duration<double>(duration).count();
#else
    std::cout << size << ',' << phase << ',' << completed << ',' << after.calls - before.calls << ','
              << after.bytes - before.bytes << ',' << duration.count() << std::endl;
#endif
}

void selection(std::size_t size, const char* phase, bool nested, bool subscribed) {
    const OptionValue item{"a"};
    std::optional<OptionValue> selected;
    int commands = 0, reads = 0, writes = 0, changes = 0;
    int values = 0, selections = 0, unexpected = 0;
    bool validChange = false;
    std::unique_ptr<Ui> ui;
    ButtonHandle command;
    ListHandle list;
    Subscription subscription;
    const auto setup = std::string("setup-") + phase;
    measure(size, setup.c_str(), [&] {
        ui = test::createUi();
        command = requireValue(ui->addButton({.id = "select", .label = u"Select"}));
        for (std::size_t i = 2; i < size; ++i)
            requireValue(ui->addButton({.id = "b" + std::to_string(i), .label = u"Run"}));
        list = requireValue(ui->addList({.id = "list", .label = u"List"}, {{item, u"Alpha", true}}));
        check(bool(list.connectSource({[&] { ++reads; return selected; }, test::ignoreNotifications})),
              "Could not attach list source");
        check(bool(list.connectImmediate([&](const Change<ListHandle>& change) {
            ++writes;
            validChange = change.field == list && !change.origin && change.value == item;
            selected = change.value;
            return Result{};
        })), "Could not attach list writer");
        check(bool(ui->onChange([&] { ++changes; })), "Could not attach change callback");
        check(bool(command.bind([&] { ++commands; return list.select(item); })), "Could not bind command");
        const auto count = requireValue(ui->semantics().children({})).size();
        if (subscribed) {
            subscription = requireValue(ui->semantics().subscribe([&](const SemanticEvent& event) {
                if (event.kind == SemanticEventKind::propertyChanged && event.ref.id == "list") {
                    if (!event.ref.item && event.property == "value") { ++values; return; }
                    if (event.ref.item == item && event.property == "selected") { ++selections; return; }
                }
                ++unexpected;
            }));
        }
        check(count == size && !selected && !writes && !changes, "Unexpected selection setup");
        reads = 0;
        return count;
    });
    measure(size, phase, [&] {
        const auto result = nested ? command.invoke() : list.select(item);
        check(bool(result), "Selection failed");
        ui->semantics().dispatchEvents();
        return writes;
    });
    check(!ui->stopReason() && commands == int(nested), "Wrong command count or UI stopped");
    check(writes == 1 && validChange && changes == 1 && selected == item, "Expected one committed selection");
    check(values == int(subscribed) && selections == int(subscribed) && !unexpected,
          "Expected one list value and one item selection event per subscriber");
    // The original tree reads the list four times per capture, before and after the operation.
    check(reads == (subscribed ? 9 : 1), "Unexpected list source read count");
    check(bool(subscription.reset()), "Could not detach semantic subscriber");
    const auto snapshot = requireValue(list.describe());
    check(snapshot.items.size() == 1 && snapshot.items.front().selected, "Selection was not retained");
}

void lifecycle(std::size_t size) {
    std::unique_ptr<Ui> ui;
    std::vector<NodeRef> ids;
    std::vector<NodeRef> misses;
    std::vector<ButtonHandle> buttons;
    measure(size, "setup", [&] {
        ui = test::createUi();
        ids.reserve(size);
        misses.reserve(size);
        buttons.reserve(size);
        for (auto i = size; i > 0; --i) ids.push_back({"b" + std::to_string(i)});
        for (auto i = size; i > 0; --i) misses.push_back({"x" + std::to_string(i)});
        return ids.size();
    });
    measure(size, "create", [&] {
        for (const auto& ref : ids)
            buttons.push_back(requireValue(ui->addButton({.id = ref.id, .label = u"Run"})));
        return buttons.size();
    });
    check(buttons.size() == size, "Expected one handle per declaration");

    auto& tree = ui->semantics();
    std::vector<NodeRef> children;
    measure(size, "traverse", [&] {
        children = requireValue(tree.children({}));
        return children.size();
    });
    check(children == ids, "Root nodes must retain declaration order");
#ifdef ISODUO_COMPONENT_BENCHMARK
    if (activeSample->phase == "create")
        return;
#endif

    // Populate lazy semantic identities once so hit rates share the same starting state.
    measure(size, "prepareLookups", [&] {
        std::size_t completed = 0;
        for (const auto& ref : ids) {
            check(requireValue(tree.get(ref)).ref == ref, "Expected the declared button");
            ++completed;
        }
        return completed;
    });
    auto lookup = [&](const char* name, std::size_t percent) {
        std::size_t hits = 0, absent = 0;
        measure(size, name, [&] {
            for (std::size_t i = 0; i < size; ++i) {
                const bool hit = (i % 2) * 50 < percent;
                const auto result = tree.get(hit ? ids[i] : misses[i]);
                if (hit) {
                    check(result && result.get()->ref == ids[i] && result.get()->role == Role::button,
                          "Lookup must find the requested button");
                    ++hits;
                } else {
                    check(result.status == Status::notFound && !result.value, "Missing id must report notFound");
                    ++absent;
                }
            }
            return hits + absent;
        });
        check(hits == size * percent / 100 && hits + absent == size, "Wrong lookup hit rate");
    };
    lookup("lookup0", 0);
    lookup("lookup50", 50);
    lookup("lookup100", 100);

    measure(size, "handles", [&] {
        std::size_t completed = 0;
        for (std::size_t i = 0; i < size; ++i) {
            const auto snapshot = requireValue(buttons[size / 2].describe());
            check(snapshot.id == ids[size / 2].id && snapshot.enabled, "Handle lost its target");
            ++completed;
        }
        return completed;
    });
    measure(size, "remove", [&] {
        std::size_t completed = 0;
        for (auto it = buttons.rbegin(); it != buttons.rend(); ++it) {
            check(bool(it->remove()), "Removal failed");
            ++completed;
        }
        return completed;
    });
    check(requireValue(tree.children({})).empty(), "Removed nodes remain in the tree");
    for (const auto& button : buttons)
        check(button.describe().status == Status::notFound, "Removed handle still live");
}

#ifdef ISODUO_COMPONENT_BENCHMARK
constexpr std::size_t updateCount = 32;

void repeatedUpdates(std::size_t size) {
    const auto ui = test::createUi();
    const auto button = requireValue(ui->addButton({.id = "changing", .label = u"Changing"}));
    for (std::size_t index = 1; index < size; ++index)
        requireValue(ui->addButton({.id = "b" + std::to_string(index), .label = u"Run"}));
    measure(size, "repeatedUpdates", [&] {
        std::size_t completed = 0;
        for (std::size_t index = 0; index < updateCount; ++index) {
            const bool enabled = index % 2 != 0;
            check(bool(button.enable(enabled)), "Button update failed");
            check(requireValue(button.describe()).enabled == enabled, "Button update did not propagate");
            ++completed;
        }
        return completed;
    });
}

void screenWorkload(std::size_t size, const char* name, bool injectExtraHit) {
    const std::string_view phase = name;
    workload::Screen screen(size);
    if (size > 100) {
        screen.width = 1280;
        screen.height = 720;
    }
    const auto initial = screen.arrange();
    check(bool(initial.result) && initial.items.size() == size, "Expected one placement per component");
    const auto* first = initial.find(screen.first);
    check(first && first->clip.contains(first->bounds.x, first->bounds.y), "First button must start visible");
    if (phase == "resizeLayout" || phase == "scrollLayout") {
        const bool resize = phase == "resizeLayout";
        if (resize) screen.width += 64;
        else check(requireValue(initial.scrollTo(*screen.ui, screen.scroll, 1)), "Expected scroll change");
        Frame updated;
        measure(size, name, [&] {
            updated = screen.arrange();
            return updated.items.size();
        });
        const auto* moved = updated.find(screen.first);
        check(bool(updated.result) && moved, "Updated frame lost its button");
        if (resize) check(updated.items[1].bounds.w == initial.items[1].bounds.w + 64,
                          "Resize must widen the progress track");
        else check(moved->bounds.y == first->bounds.y - 1 && moved->bounds.w == first->bounds.w,
                   "Scroll must shift the content without resizing it");
    } else if (phase == "hit" || phase == "miss") {
        const bool hit = phase == "hit";
        const auto* target = hit ? first : initial.find(screen.last);
        check(target != nullptr, "Expected the hit-test target to be placed");
        const int x = target->bounds.x + target->bounds.w / 2;
        const int y = target->bounds.y + target->bounds.h / 2;
        check(target->clip.contains(x, y) == hit, "Expected distinct visible and clipped targets");
        const bool inject = hit && injectExtraHit;
        measure(size, name, [&] {
            std::size_t completed = 0;
            for (std::size_t index = 0; index < updateCount + static_cast<std::size_t>(inject); ++index) {
                const auto result = initial.hit(x, y);
                if (hit) check(requireValue(result) == first, "Hit must identify the first button");
                else check(result.status == Status::notFound && !result.value, "Clipped point must miss");
                ++completed;
            }
            return completed;
        });
    } else {
        detail::RecordingCanvas canvas(screen.width, screen.height, {0, 0, 0});
        auto& state = detail::access(*screen.ui);
        using Type = detail::DrawCommand::Type;
        measure(size, name, [&] {
            for (const auto& item : initial.items) {
                canvas.clip = item.clip;
                auto semantics = state.describe(item.id);
                check(semantics.has_value(), "Placed component must remain live");
                canvas.beginGroup(item.id, false, false);
                workload::GeometryPaint paint(screen, item, *semantics, canvas);
                detail::componentType(item.kind).paint(paint);
                canvas.endGroup();
            }
            return std::count_if(canvas.list.commands.begin(), canvas.list.commands.end(),
                                 [](const auto& command) { return command.type == Type::beginGroup; });
        });
        const auto& commands = canvas.list.commands;
        check(commands.front().type == Type::clear, "Draw list must start with a clear");
        auto cursor = commands.begin() + 1;
        for (const auto& item : initial.items) {
            check(cursor != commands.end() && cursor->type == Type::beginGroup && cursor->owner == item.id,
                  "Draw groups must follow placement order");
            ++cursor;
            const int expectedPrimitives = item.kind == ComponentKind::button ? 2 : 1;
            for (int primitive = 0; primitive < expectedPrimitives; ++primitive) {
                check(cursor != commands.end() && cursor->type == Type::clip && cursor->rect == item.clip,
                      "Draw primitive must retain the placement clip");
                ++cursor;
                check(cursor != commands.end() && (cursor->type == Type::fill || cursor->type == Type::rounded),
                      "Expected a geometry primitive");
                ++cursor;
            }
            check(cursor != commands.end() && cursor->type == Type::endGroup, "Unexpected extra primitives");
            ++cursor;
        }
        check(cursor == commands.end(), "Unexpected trailing draw commands");
    }
}

template<class Work>
void registerWorkload(const char* phase, Work work, std::size_t expected = 0, bool screen = false) {
    auto* registration = benchmark::RegisterBenchmark(phase, [=](benchmark::State& state) {
        const auto size = static_cast<std::size_t>(state.range(0));
        Allocations total;
        try {
            for (auto iteration : state) {
                (void)iteration;
                test::checks = 0;
                Sample sample{.phase = phase, .allocated = {}};
                activeSample = &sample;
                work(size);
                activeSample = nullptr;
                check(sample.completed == (expected ? expected : size), "Unexpected completed operation count");
                check(sample.seconds > 0, "Invalid sample duration");
                total.calls += sample.allocated.calls;
                total.bytes += sample.allocated.bytes;
                state.SetIterationTime(sample.seconds);
            }
            state.counters["completed"] = benchmark::Counter(
                static_cast<double>(expected ? expected : size), benchmark::Counter::kDefaults);
            state.counters["allocations"] = benchmark::Counter(
                static_cast<double>(total.calls), benchmark::Counter::kAvgIterations);
            state.counters["requested_bytes"] = benchmark::Counter(
                static_cast<double>(total.bytes), benchmark::Counter::kAvgIterations);
        } catch (const std::exception& error) {
            activeSample = nullptr;
            failed = true;
            state.SkipWithError(error.what());
        }
    })->Arg(100)->Arg(1000)->UseManualTime()->Unit(benchmark::kNanosecond);
    if (!screen) registration->Arg(10000);
}
#endif
}

int main(int argc, char** argv) {
#ifdef ISODUO_COMPONENT_BENCHMARK
    const bool injectExtraHit = argc > 1 && std::string_view(argv[1]) == "--inject-extra-hit";
    if (injectExtraHit) {
        std::move(argv + 2, argv + argc + 1, argv + 1);
        --argc;
    }
    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv))
        return 1;
    benchmark::AddCustomContext("revision", ISODUO_WORKLOAD_REVISION);
    benchmark::AddCustomContext("source_dirty", ISODUO_WORKLOAD_DIRTY);
    benchmark::AddCustomContext("compiler", ISODUO_WORKLOAD_COMPILER);
    benchmark::AddCustomContext("configuration", ISODUO_WORKLOAD_CONFIG);
    benchmark::AddCustomContext("build_signature", ISODUO_WORKLOAD_BUILD_SIGNATURE);
    benchmark::AddCustomContext("machine_signature", ISODUO_WORKLOAD_MACHINE_SIGNATURE);
#ifdef ISODUO_WORKLOAD_NO_ALLOCATIONS
    benchmark::AddCustomContext("allocation_instrumentation", "off");
#else
    benchmark::AddCustomContext("allocation_instrumentation", "scalar_new");
#endif
    registerWorkload("create", lifecycle);
    registerWorkload("remove", lifecycle);
    registerWorkload("propagate", [](std::size_t size) { selection(size, "propagate", false, false); }, 1);
    registerWorkload("repeatedUpdates", repeatedUpdates, updateCount);
    for (const char* phase : {"resizeLayout", "scrollLayout", "hit", "miss", "drawList"})
        registerWorkload(phase, [phase, injectExtraHit](std::size_t size) { screenWorkload(size, phase, injectExtraHit); },
                         std::string_view(phase) == "hit" || std::string_view(phase) == "miss" ? updateCount : 0, true);
    // Prime lazy runtime state before the first reported repetition. Each
    // reported iteration still constructs and checks its own fixture.
    try {
        Sample warmup{.phase = {}, .allocated = {}};
        activeSample = &warmup;
        lifecycle(100);
        selection(100, "propagate", false, false);
        repeatedUpdates(100);
        activeSample = nullptr;
    } catch (const std::exception& error) {
        std::cerr << "Workload warmup failed: " << error.what() << '\n';
        benchmark::Shutdown();
        return 1;
    }
    const auto matched = benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return failed || matched == 0 ? 1 : 0;
#else
    try {
        std::cout << "compiler=" ISODUO_WORKLOAD_COMPILER " config=" ISODUO_WORKLOAD_CONFIG "\n"
                     "components,phase,completed,allocations,bytes,ns\n";
        for (std::size_t size : {100, 1000, 10000}) {
            if (argc == 2 && std::to_string(size) == argv[1]) {
                lifecycle(size);
                selection(size, "single", false, false);
                selection(size, "nested", true, false);
                selection(size, "singleSubscribed", false, true);
                selection(size, "nestedSubscribed", true, true);
                return 0;
            }
        }
        std::cerr << "Expected component count 100, 1000 or 10000\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
#endif
}
