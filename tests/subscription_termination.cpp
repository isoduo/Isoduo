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

int run(int argc, ProcessChar* argv[], ProcessChar* childMode) {
    if (argc == 2 && std::basic_string_view<ProcessChar>(argv[1]) == childMode) {
        // #145 Q12: a disconnection exception during Subscription destruction must terminate.
        try {
            isoduo::Subscription subscription([] { throw std::runtime_error("disconnection failed"); });
            std::set_terminate([] { std::_Exit(terminated); });
        } catch (...) {
            std::cerr << "Disconnection exception escaped the destructor\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }
    if (argc != 1) return EXIT_FAILURE;

    const auto exitCode = isoduo::test::subprocessExitCode(argv[0], childMode);
    if (exitCode == terminated) return EXIT_SUCCESS;
    if (exitCode)
        std::cerr << "Expected the terminate handler's exit code, got " << *exitCode << '\n';
    else
        std::cerr << "Child could not start or did not report an exit code\n";
    return EXIT_FAILURE;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    wchar_t childMode[] = L"--throw-on-disconnect";
    return run(argc, argv, childMode);
}
#else
int main(int argc, char* argv[]) {
    char childMode[] = "--throw-on-disconnect";
    return run(argc, argv, childMode);
}
#endif
