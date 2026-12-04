#pragma once

#include <logos_caller.h>

// Sets the caller the module sees until the scope ends.
struct CallerScope {
    explicit CallerScope(const char* caller_json) { logos::detail::setCallCaller(caller_json); }
    ~CallerScope() { logos::detail::setCallCaller(nullptr); }
};

inline const char* const HOST_CALLER = R"({"kind":"host"})";
