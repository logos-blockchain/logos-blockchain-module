#include "authorization.h"

namespace authorization {
    const std::set<std::string> trusted_modules = {};

    bool is_trusted_module(const logos::LogosCaller& caller, const std::set<std::string>& trusted) {
        return caller.isModule() && trusted.count(caller.name) > 0;
    }

    bool is_trusted(const logos::LogosCaller& caller, const std::set<std::string>& trusted) {
        return caller.isHost() || is_trusted_module(caller, trusted);
    }

    std::string describe(const logos::LogosCaller& caller) {
        switch (caller.kind) {
        case logos::CallerKind::Host:
            return "host";
        case logos::CallerKind::Module:
            return "module '" + caller.name + "'";
        case logos::CallerKind::Derived:
            return "derived '" + caller.parent + "/" + caller.leaf + "'";
        case logos::CallerKind::Operator:
            return "operator '" + caller.name + "'";
        default:
            return "unknown";
        }
    }

    StdLogosResult denied(const logos::LogosCaller& caller) {
        return {false, {}, "Caller not allowed: " + describe(caller)};
    }
} // namespace authorization
