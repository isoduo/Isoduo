#include <atomic>
#include <barrier>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view mode = argv[1];
    if (mode != "race" && mode != "synchronized") return 2;

    // One access pair can be missed when both land at the same moment, so repeat it.
    constexpr int rounds = 1000;
    std::barrier start(2);
    std::atomic<int> synchronizedCount{0};
    int unsynchronizedCount = 0;
    const auto increment = [&] {
        for (int round = 0; round < rounds; ++round) {
            start.arrive_and_wait();
            if (mode == "race") {
                ++unsynchronizedCount;
            } else {
                ++synchronizedCount;
            }
        }
    };
    std::thread worker(increment);
    increment();
    worker.join();
    return mode == "race" || synchronizedCount == 2 * rounds ? 0 : 1;
}
