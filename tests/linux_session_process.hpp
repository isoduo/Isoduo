#pragma once

#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace session {
using namespace std::chrono_literals;
using Command = std::vector<std::string>;

inline pid_t start(Command command, const char* output = nullptr) {
    std::vector<char*> args;
    for (auto& part : command) args.push_back(part.data());
    args.push_back(nullptr);
    const auto pid = fork();
    if (pid < 0) throw std::runtime_error("Cannot fork " + command.front());
    if (!pid) {
        if (output) {
            const int fd = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0) _exit(126);
            close(fd);
        }
        execvp(args.front(), args.data());
        perror(args.front());
        _exit(127);
    }
    return pid;
}

inline int finish(pid_t pid) {
    int status;
    if (waitpid(pid, &status, 0) != pid) throw std::runtime_error("Cannot wait for process");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

inline std::string readFile(const char* name) {
    std::ifstream input(name);
    return {std::istreambuf_iterator<char>(input), {}};
}

template<class Predicate>
void await(const char* message, Predicate ready) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    do {
        if (ready()) return;
        std::this_thread::sleep_for(40ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error(message);
}
}
