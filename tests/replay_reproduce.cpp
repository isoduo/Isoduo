// Reproduces a Settings Demo denial from the trace file named on the command line.
#include "settings_replay.hpp"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: isoduo_replay_reproduce <trace-file>\n");
        return 2;
    }
    const auto failure = settingsReplay::reproduce(argv[1]);
    if (!failure.empty()) {
        std::fprintf(stderr, "%s\n", failure.c_str());
        return 1;
    }
    std::printf("The denied save reproduced\n");
}
