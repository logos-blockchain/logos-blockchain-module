// Unit tests for the caller checks in authorization.h.

#include <logos_test.h>
#include "authorization.h"
#include "test_callers.h"

#include <set>
#include <string>

static const std::set<std::string> TRUSTED = {"wallet_ui"};

static StdLogosResult gated_call() {
    REQUIRE_CALLER_TRUSTED();
    return {true};
}

static StdLogosResult host_only_call() {
    REQUIRE_CALLER_HOST();
    return {true};
}

LOGOS_TEST(authorization_refuses_no_caller) {
    LOGOS_ASSERT_FALSE(authorization::is_trusted(logos::currentCaller(), TRUSTED));
}

LOGOS_TEST(authorization_allows_host) {
    LOGOS_ASSERT_TRUE(authorization::is_trusted(logos::parseCaller(HOST_CALLER), TRUSTED));
}

LOGOS_TEST(authorization_refuses_untrusted_module) {
    LOGOS_ASSERT_FALSE(authorization::is_trusted(logos::parseCaller(R"({"kind":"module","name":"evil_module"})"), TRUSTED));
}

LOGOS_TEST(authorization_allows_trusted_module) {
    LOGOS_ASSERT_TRUE(authorization::is_trusted(logos::parseCaller(R"({"kind":"module","name":"wallet_ui"})"), TRUSTED));
    LOGOS_ASSERT_TRUE(
        authorization::is_trusted(logos::parseCaller(R"({"kind":"module","name":"wallet_ui","instance":"a41f"})"), TRUSTED)
    );
}

LOGOS_TEST(authorization_refuses_other_callers) {
    for (const char* json : {
             R"({"kind":"unknown"})",
             R"({"kind":"derived","parent":"wallet_ui","leaf":"view"})",
             R"({"kind":"operator","name":"wallet_ui"})",
             R"({"kind":"future_kind","name":"wallet_ui"})",
             R"({"kind":"module"})",
             "not json",
             "",
         }) {
        LOGOS_ASSERT_FALSE(authorization::is_trusted(logos::parseCaller(json), TRUSTED));
    }
}

LOGOS_TEST(authorization_trusts_no_module_by_default) {
    LOGOS_ASSERT_FALSE(authorization::is_trusted(logos::parseCaller(R"({"kind":"module","name":"wallet_ui"})")));
}

LOGOS_TEST(authorization_describes_each_caller) {
    LOGOS_ASSERT_EQ(authorization::describe(logos::parseCaller(HOST_CALLER)), std::string("host"));
    LOGOS_ASSERT_EQ(
        authorization::describe(logos::parseCaller(R"({"kind":"module","name":"evil_module"})")),
        std::string("module 'evil_module'")
    );
    LOGOS_ASSERT_EQ(
        authorization::describe(logos::parseCaller(R"({"kind":"derived","parent":"wallet_ui","leaf":"view"})")),
        std::string("derived 'wallet_ui/view'")
    );
    LOGOS_ASSERT_EQ(
        authorization::describe(logos::parseCaller(R"({"kind":"operator","name":"ops"})")), std::string("operator 'ops'")
    );
    LOGOS_ASSERT_EQ(authorization::describe(logos::parseCaller("")), std::string("unknown"));
}

LOGOS_TEST(require_caller_trusted_allows_host) {
    CallerScope host(HOST_CALLER);
    LOGOS_ASSERT_TRUE(gated_call().success);
}

LOGOS_TEST(require_caller_trusted_refuses_no_caller) {
    StdLogosResult result = gated_call();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_EQ(result.error, std::string("Caller not allowed: unknown"));
}

LOGOS_TEST(require_caller_trusted_names_the_refused_caller) {
    CallerScope scope(R"({"kind":"module","name":"evil_module"})");
    StdLogosResult result = gated_call();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_EQ(result.error, std::string("Caller not allowed: module 'evil_module'"));
}

LOGOS_TEST(require_caller_host_allows_host) {
    CallerScope host(HOST_CALLER);
    LOGOS_ASSERT_TRUE(host_only_call().success);
}

LOGOS_TEST(require_caller_host_refuses_no_caller) {
    StdLogosResult result = host_only_call();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_EQ(result.error, std::string("Caller not allowed: unknown"));
}

LOGOS_TEST(require_caller_host_refuses_modules) {
    CallerScope scope(R"({"kind":"module","name":"wallet_ui"})");
    StdLogosResult result = host_only_call();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_EQ(result.error, std::string("Caller not allowed: module 'wallet_ui'"));
}
