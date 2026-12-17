#pragma once

#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>

class InitStage {
public:
    explicit InitStage(const char* name) : name_(name) { log("begin"); }
    ~InitStage() { if (!finished_) log("failed"); }
    void finish(const char* outcome = "ok") {
        log(outcome);
        finished_ = true;
    }

private:
    void log(const char* outcome) const {
        if (const char* trace = std::getenv("GKD_DAP_TRACE_INIT"); trace && trace[0] == '1')
            std::fprintf(stderr, "INIT %s %s\n", name_, outcome);
    }

    const char* name_;
    bool finished_ = false;
};

template<class Function>
auto initStep(const char* name, Function&& operation) {
    InitStage stage(name);
    if constexpr (std::is_void_v<std::invoke_result_t<Function>>) {
        std::forward<Function>(operation)();
        stage.finish();
    } else {
        auto result = std::forward<Function>(operation)();
        stage.finish();
        return result;
    }
}
