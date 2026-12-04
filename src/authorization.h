#pragma once

#include <set>
#include <string>

#include <logos_caller.h>
#include <logos_result.h>

namespace authorization {
    extern const std::set<std::string> trusted_modules;

    bool is_trusted_module(const logos::LogosCaller& caller, const std::set<std::string>& trusted);
    bool is_trusted(const logos::LogosCaller& caller, const std::set<std::string>& trusted = trusted_modules);
    std::string describe(const logos::LogosCaller& caller);
    StdLogosResult denied(const logos::LogosCaller& caller);
} // namespace authorization

#define REQUIRE_TRUSTED_CALLER()                                                                                       \
    do {                                                                                                               \
        const logos::LogosCaller& current_caller = logos::currentCaller();                                             \
        if (!authorization::is_trusted(current_caller)) {                                                              \
            return authorization::denied(current_caller);                                                              \
        }                                                                                                              \
    } while (0)
