#include <limits>
#include <string_view>
#include <thread>

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    const std::string_view detector(argv[1]);
    if (detector == "address") {
        auto* value = new int[1]{};
        volatile int index = 1;
        volatile int observed = value[index];
        delete[] value;
        return observed == 0 ? 0 : 3;
    }
    if (detector == "undefined") {
        volatile int maximum = std::numeric_limits<int>::max();
        volatile int observed = maximum + 1;
        return observed == 0 ? 3 : 0;
    }
    if (detector == "leak") {
        // Exit the allocating thread so its stack and registers cannot keep the allocation reachable.
        std::thread([] {
            volatile int* value = new int(42);
            *value = 43;
        }).join();
        return 0;
    }
    return 2;
}
