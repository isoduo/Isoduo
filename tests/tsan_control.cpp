#include <atomic>
#include <barrier>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view mode = argv[1];
    if (mode != "race" && mode != "synchronized") return 2;

    std::barrier start(2);
    std::atomic<int> synchronizedCount{0};
    int unsynchronizedCount = 0;
    const auto increment = [&] {
        start.arrive_and_wait();
        if (mode == "race") {
            ++unsynchronizedCount;
        } else {
            ++synchronizedCount;
        }
    };
    std::thread worker(increment);
    increment();
    worker.join();
    return mode == "race" || synchronizedCount == 2 ? 0 : 1;
}
