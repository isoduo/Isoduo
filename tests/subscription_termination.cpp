#include <isoduo/semantics.hpp>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include "subprocess.hpp"

namespace {
using isoduo::test::ProcessChar;

// A distinctive exit status distinguishes std::terminate from a launch failure or a crash.
constexpr int terminated = 86;

int run(int argc, ProcessChar* argv[], ProcessChar* destructionMode, ProcessChar* assignmentMode) {
    if (argc == 2) {
        const std::basic_string_view<ProcessChar> mode(argv[1]);
        if (mode != destructionMode && mode != assignmentMode) return EXIT_FAILURE;
        // #145 Q12: a disconnection exception during destruction or move assignment must terminate.
        try {
            isoduo::Subscription subscription([] { throw std::runtime_error("disconnection failed"); });
            std::set_terminate([] { std::_Exit(terminated); });
            if (mode == assignmentMode) subscription = isoduo::Subscription{};
        } catch (...) {
            std::cerr << "Disconnection exception escaped subscription cleanup\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }
    if (argc != 1) return EXIT_FAILURE;

    for (auto* mode : {destructionMode, assignmentMode}) {
        const auto exitCode = isoduo::test::subprocessExitCode(argv[0], mode);
        if (exitCode == terminated) continue;
        if (exitCode)
            std::cerr << "Expected the terminate handler's exit code, got " << *exitCode << '\n';
        else
            std::cerr << "Child could not start or did not report an exit code\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    wchar_t destructionMode[] = L"--throw-on-destruction", assignmentMode[] = L"--throw-on-move-assignment";
    return run(argc, argv, destructionMode, assignmentMode);
}
#else
int main(int argc, char* argv[]) {
    char destructionMode[] = "--throw-on-destruction", assignmentMode[] = "--throw-on-move-assignment";
    return run(argc, argv, destructionMode, assignmentMode);
}
#endif
