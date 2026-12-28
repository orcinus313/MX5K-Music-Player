#pragma once
// Runs one of the scripts of this system that start and stop the services of a page.
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <functional>
#include <thread>


// True when it has ended well. While it runs, wanted is asked again and again; its first no breaks it off.
inline bool runScript(const char* program, const char* what, const std::function<bool()>& wanted = {}) {
    pid_t child = 0;
    char* const arguments[] = {const_cast<char*>(program), const_cast<char*>(what), nullptr};
    if (posix_spawn(&child, program, nullptr, nullptr, arguments, environ) != 0) return false;
    int status = 0;
    bool told = false;
    while (waitpid(child, &status, WNOHANG) == 0) {
        if (wanted && !told && !wanted()) {
            kill(child, SIGTERM);
            told = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
