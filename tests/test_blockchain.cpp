// Unit tests for LogosBlockchainModule.
// All logos_blockchain C functions are mocked at link time via mock_logos_blockchain.cpp.

#include <logos_test.h>
#include "logos_blockchain_module.h"

#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

// 64-char hex string = 32 bytes (valid address/hash)
static const std::string VALID_HEX(64, 'a');
static const std::string VALID_HEX_WITH_PREFIX = "0x" + std::string(64, 'b');

static bool contains(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}

// RAII wrapper for a temporary directory (removed on destruction).
struct TempDir {
    fs::path path;
    TempDir() {
        char tmpl[] = "/tmp/logos-blockchain-test-XXXXXX";
        char* dir = mkdtemp(tmpl);
        if (dir) path = dir;
    }
    ~TempDir() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
    bool isValid() const { return !path.empty(); }
    std::string filePath(const std::string& name) const { return (path / name).string(); }
};

// Helper: create a module with a running (mocked) node.
static LogosBlockchainModule* createStartedModule(LogosTestContext& t, TempDir& tmpDir) {
    auto* module = new LogosBlockchainModule();

    t.mockCFunction("start_lb_node").returns(1);
    t.mockCFunction("subscribe_to_new_blocks").returns(0);

    StdLogosResult rc = module->start(tmpDir.filePath("config.json"), "");
    if (!rc.success) {
        delete module;
        return nullptr;
    }
    return module;
}

// ============================================================================
// generate_user_config
// ============================================================================

LOGOS_TEST(generate_user_config_returns_0_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_user_config").returns(0);

    LOGOS_ASSERT_TRUE(module.generate_user_config(R"({"output":"/tmp/test-config.json"})").success);
    LOGOS_ASSERT(t.cFunctionCalled("generate_user_config"));
}

// Set by tests: what the mock generate_user_config writes to the output path (mock_logos_blockchain.cpp).
extern std::string g_generatedConfigText;

// The config holds the node's network key, so the module leaves it readable only by its owner.
LOGOS_TEST(generate_user_config_leaves_the_config_readable_only_by_its_owner) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());
    LogosBlockchainModule module;
    const std::string output = tmpDir.filePath("user_config.yaml");

    t.mockCFunction("generate_user_config").returns(0);
    g_generatedConfigText = "network: {}\n";
    const StdLogosResult result = module.generate_user_config(nlohmann::json{{"output", output}}.dump());
    g_generatedConfigText.clear();

    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(fs::status(output).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
}

LOGOS_TEST(generate_user_config_returns_1_on_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_user_config").returns(1);

    LOGOS_ASSERT_FALSE(module.generate_user_config("{}").success);
}

LOGOS_TEST(generate_user_config_from_json_string) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_user_config").returns(0);

    LOGOS_ASSERT_TRUE(module.generate_user_config(R"({"output":"/tmp/out.json"})").success);
    LOGOS_ASSERT(t.cFunctionCalled("generate_user_config"));
}

// The mock records the paths handed to the FFI (see mock_logos_blockchain.cpp).
extern std::string g_lastGeneratedOutput;
extern std::string g_lastGeneratedStatePath;
extern std::string g_lastGeneratedStoragePath;
extern std::string g_lastParticipateExternalPort;
extern std::string g_lastGeneratedLogsPath;

static void clearGeneratedPaths() {
    g_lastGeneratedOutput.clear();
    g_lastGeneratedStatePath.clear();
    g_lastGeneratedStoragePath.clear();
    g_lastGeneratedLogsPath.clear();
}

// Basecamp opts in with the flag: output and state/storage/logs are routed under
// the per-instance persistence dir. The output keeps its given path as the
// relative part below the base.
LOGOS_TEST(generate_user_config_routes_paths_under_persistence_when_flagged) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", "/persist/data");

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();

    StdLogosResult result =
        module.generate_user_config(R"({"output":"config/user_config.yaml","use_persistence_paths":true})");
    LOGOS_ASSERT_TRUE(result.success);
    // The resolved config path is returned for the caller to hand to start().
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("/persist/data/config/user_config.yaml"));
    LOGOS_ASSERT_EQ(g_lastGeneratedOutput, std::string("/persist/data/config/user_config.yaml"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStatePath, std::string("/persist/data/state"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStoragePath, std::string("<null>"));
    LOGOS_ASSERT_EQ(g_lastGeneratedLogsPath, std::string("/persist/data/logs"));
}

// A root-anchored output (the UI's "//user_config.yaml" artifact) is treated as
// relative to the base, not written to the read-only filesystem root.
LOGOS_TEST(generate_user_config_routes_root_anchored_output_under_persistence) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", "/persist/data");

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();

    LOGOS_ASSERT_TRUE(
        module.generate_user_config(R"({"output":"//user_config.yaml","use_persistence_paths":true})").success);
    LOGOS_ASSERT_EQ(g_lastGeneratedOutput, std::string("/persist/data/user_config.yaml"));
}

// With no output given, the config defaults to <base>/user_config.yaml.
LOGOS_TEST(generate_user_config_defaults_output_under_persistence) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", "/persist/data");

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();

    LOGOS_ASSERT_TRUE(module.generate_user_config(R"({"use_persistence_paths":true})").success);
    LOGOS_ASSERT_EQ(g_lastGeneratedOutput, std::string("/persist/data/user_config.yaml"));
}

// A host load WITHOUT the flag (e.g. logoscore-cli) does NOT redirect any path,
// even though the persistence path is populated.
LOGOS_TEST(generate_user_config_host_without_flag_leaves_paths_unset) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", "/persist/data");

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();

    StdLogosResult result = module.generate_user_config(R"({"output":"/tmp/out.json"})");
    LOGOS_ASSERT_TRUE(result.success);
    // Without routing, the caller's output is returned unchanged.
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("/tmp/out.json"));
    LOGOS_ASSERT_EQ(g_lastGeneratedOutput, std::string("/tmp/out.json"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStatePath, std::string("<null>"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStoragePath, std::string("<null>"));
    LOGOS_ASSERT_EQ(g_lastGeneratedLogsPath, std::string("<null>"));
}

// An explicitly provided path wins over the flag; the others are still routed.
LOGOS_TEST(generate_user_config_explicit_path_wins_over_flag) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", "/persist/data");

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();

    LOGOS_ASSERT_TRUE(
        module.generate_user_config(
            R"({"output":"/tmp/out.json","state_path":"/tmp/state","use_persistence_paths":true})").success);
    LOGOS_ASSERT_EQ(g_lastGeneratedStatePath, std::string("/tmp/state"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStoragePath, std::string("<null>"));
    LOGOS_ASSERT_EQ(g_lastGeneratedLogsPath, std::string("/persist/data/logs"));
}

// The flag with no host context (standalone) leaves paths unset.
LOGOS_TEST(generate_user_config_flag_without_context_leaves_paths_unset) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();

    LOGOS_ASSERT_TRUE(
        module.generate_user_config(R"({"output":"/tmp/out.json","use_persistence_paths":true})").success);
    LOGOS_ASSERT_EQ(g_lastGeneratedOutput, std::string("/tmp/out.json"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStatePath, std::string("<null>"));
    LOGOS_ASSERT_EQ(g_lastGeneratedStoragePath, std::string("<null>"));
    LOGOS_ASSERT_EQ(g_lastGeneratedLogsPath, std::string("<null>"));
}

LOGOS_TEST(generate_user_config_with_all_fields) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_user_config").returns(0);

    std::string args = R"({
        "initial_peers": ["peer1", "peer2"],
        "output": "/tmp/out.json",
        "net_port": 9000,
        "blend_port": 9001,
        "http_addr": "0.0.0.0:8080",
        "external_address": "1.2.3.4",
        "state_path": "/tmp/state",
        "ibd": true,
        "log_filter": "warn,logos_blockchain=debug",
        "kms_file": "/tmp/kms.yaml"
    })";

    LOGOS_ASSERT_TRUE(module.generate_user_config(args).success);
}

// ============================================================================
// State management — does_state_exist / purge_state
// ============================================================================

// Writes `content` to `path`, creating the parent directories.
static void writeFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    FILE* f = fopen(path.string().c_str(), "wb");
    if (f) {
        fwrite(content.data(), 1, content.size(), f);
        fclose(f);
    }
}

LOGOS_TEST(does_state_exist_tracks_the_routed_directory) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());

    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", tmpDir.path.string());

    StdLogosResult before = module.does_state_exist();
    LOGOS_ASSERT_TRUE(before.success);
    LOGOS_ASSERT_FALSE(before.value.get<bool>());

    // The directory generate_user_config hands the node.
    writeFile(tmpDir.path / "state" / "chain.bin", "chain-state");

    StdLogosResult after = module.does_state_exist();
    LOGOS_ASSERT_TRUE(after.success);
    LOGOS_ASSERT_TRUE(after.value.get<bool>());
}

// Nothing was laid out by the module, so there is no directory to report on.
LOGOS_TEST(does_state_exist_errors_without_a_persistence_path) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    StdLogosResult result = module.does_state_exist();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "persistence path"));
}

// The config and keystore stay, so the node keeps its identity and resyncs.
LOGOS_TEST(purge_state_removes_the_state_directory_only) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());

    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", tmpDir.path.string());
    writeFile(tmpDir.path / "state" / "chain.bin", "chain-state");
    writeFile(tmpDir.path / "state" / "blocks" / "000001.sst", "nested");
    // The other two directories generate_user_config routes, plus the config.
    writeFile(tmpDir.path / "db" / "blocks.db", "db");
    writeFile(tmpDir.path / "logs" / "node.log", "log");
    writeFile(tmpDir.path / "user_config.yaml", "config: yes");

    LOGOS_ASSERT_TRUE(module.purge_state().success);

    LOGOS_ASSERT_FALSE(fs::exists(tmpDir.path / "state"));
    LOGOS_ASSERT_TRUE(fs::exists(tmpDir.path / "db" / "blocks.db"));
    LOGOS_ASSERT_TRUE(fs::exists(tmpDir.path / "logs" / "node.log"));
    LOGOS_ASSERT_TRUE(fs::exists(tmpDir.path / "user_config.yaml"));
}

// Purging an instance that never ran is a no-op, not an error.
LOGOS_TEST(purge_state_succeeds_when_there_is_nothing_to_remove) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());

    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", tmpDir.path.string());

    LOGOS_ASSERT_TRUE(module.purge_state().success);
}

LOGOS_TEST(purge_state_refuses_while_the_node_is_running) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());

    LogosBlockchainModule* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT(module != nullptr);
    module->_logosCoreSetContext_("/mod", "id", tmpDir.path.string());
    writeFile(tmpDir.path / "state" / "chain.bin", "chain-state");

    StdLogosResult result = module->purge_state();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Stop it before purging"));
    LOGOS_ASSERT_TRUE(fs::exists(tmpDir.path / "state"));

    delete module;
}

// The drift guard: whatever path generate_user_config hands the node is the one
// purge_state removes.
LOGOS_TEST(purge_state_removes_the_path_generate_user_config_routes_to) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());

    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", tmpDir.path.string());

    t.mockCFunction("generate_user_config").returns(0);
    clearGeneratedPaths();
    LOGOS_ASSERT_TRUE(module.generate_user_config(R"({"use_persistence_paths":true})").success);

    writeFile(fs::path(g_lastGeneratedStatePath) / "chain.bin", "chain-state");
    LOGOS_ASSERT_TRUE(module.does_state_exist().value.get<bool>());

    LOGOS_ASSERT_TRUE(module.purge_state().success);
    LOGOS_ASSERT_FALSE(fs::exists(g_lastGeneratedStatePath));
}

// An unreadable directory is reported, not folded into "no state".
LOGOS_TEST(does_state_exist_errors_when_the_directory_cannot_be_read) {
    auto t = LogosTestContext("blockchain_module");
    if (geteuid() == 0) {
        return; // root ignores the permission bits this relies on
    }

    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());
    const fs::path instance = tmpDir.path / "instance";
    fs::create_directories(instance / "state");

    LogosBlockchainModule module;
    module._logosCoreSetContext_("/mod", "id", instance.string());
    fs::permissions(instance, fs::perms::none);

    StdLogosResult result = module.does_state_exist();
    fs::permissions(instance, fs::perms::owner_all); // let TempDir clean up

    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Failed to check"));
}

LOGOS_TEST(purge_state_requires_a_persistence_path) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    StdLogosResult result = module.purge_state();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "persistence path"));
}

// ============================================================================
// No-node error paths — all methods should fail gracefully
// ============================================================================

LOGOS_TEST(stop_without_node_returns_1) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.stop().success);
}

LOGOS_TEST(wallet_get_balance_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.wallet_get_balance(VALID_HEX, std::nullopt);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(wallet_transfer_funds_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "100", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(leader_claim_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.leader_claim();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(channel_deposit_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.channel_deposit(VALID_HEX, VALID_HEX, "100", "", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(channel_deposit_with_notes_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.channel_deposit_with_notes(
        VALID_HEX, {VALID_HEX}, "", VALID_HEX, {VALID_HEX}, "0", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(wallet_get_notes_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.wallet_get_notes(VALID_HEX, "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(wallet_get_leader_aged_notes_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.wallet_get_leader_aged_notes("");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(wallet_get_known_addresses_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.wallet_get_known_addresses().success);
}

LOGOS_TEST(blend_join_as_core_node_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.blend_join_as_core_node("locator1", VALID_HEX);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(blend_info_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.blend_info();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(blend_requirements_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.blend_requirements();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("blend_requirements"));
}

LOGOS_TEST(blend_withdraw_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.blend_withdraw();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("blend_withdraw"));
}

LOGOS_TEST(blend_rewards_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.blend_rewards();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("blend_rewards"));
}

LOGOS_TEST(blend_status_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.blend_status();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("blend_status"));
}

LOGOS_TEST(get_chain_id_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.get_chain_id();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(get_fork_digest_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.get_fork_digest();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(collect_open_metrics_text_without_node_returns_empty) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_TRUE(module.collectOpenMetricsText().empty());
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("get_open_metrics"));
}

LOGOS_TEST(get_network_info_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.get_network_info();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(get_block_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.get_block(VALID_HEX).success);
}

LOGOS_TEST(get_blocks_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.get_blocks(0, 10).success);
}

LOGOS_TEST(get_transaction_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.get_transaction(VALID_HEX).success);
}

LOGOS_TEST(get_cryptarchia_info_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.get_cryptarchia_info().success);
}

LOGOS_TEST(get_block_events_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.get_block_events(VALID_HEX).success);
}

LOGOS_TEST(get_time_info_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    LOGOS_ASSERT_FALSE(module.get_time_info().success);
}

LOGOS_TEST(pow_start_mining_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_start_mining();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_stop_mining_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_stop_mining();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_start_auto_claim_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_start_auto_claim();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_stop_auto_claim_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_stop_auto_claim();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_claim_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_claim("");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_claimable_rewards_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_claimable_rewards();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_status_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_status();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_set_mining_settings_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_set_mining_settings("{}");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(pow_set_auto_claim_settings_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.pow_set_auto_claim_settings("{}");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(get_channel_state_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.get_channel_state(VALID_HEX);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(wallet_fund_tx_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.wallet_fund_tx("{}");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

LOGOS_TEST(submit_signed_transaction_without_node_returns_error) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;
    StdLogosResult result = module.submit_signed_transaction("{}");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "not running"));
}

// ============================================================================
// Node lifecycle (start / stop)
// ============================================================================

LOGOS_TEST(start_succeeds_with_mocked_dependencies) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());

    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);
    LOGOS_ASSERT(t.cFunctionCalled("start_lb_node"));
    LOGOS_ASSERT(t.cFunctionCalled("subscribe_to_new_blocks"));
    LOGOS_ASSERT(t.cFunctionCalled("subscribe_to_processed_blocks"));
    LOGOS_ASSERT(t.cFunctionCalled("subscribe_to_lib_blocks"));
    delete module;
}

LOGOS_TEST(start_fails_when_processed_blocks_subscription_fails) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LogosBlockchainModule module;

    t.mockCFunction("start_lb_node").returns(1);
    t.mockCFunction("subscribe_to_new_blocks").returns(0);
    t.mockCFunction("subscribe_to_processed_blocks").returns(1);

    LOGOS_ASSERT_FALSE(module.start(tmpDir.filePath("config.json"), "").success);
}

LOGOS_TEST(start_fails_when_lib_blocks_subscription_fails) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LogosBlockchainModule module;

    t.mockCFunction("start_lb_node").returns(1);
    t.mockCFunction("subscribe_to_new_blocks").returns(0);
    t.mockCFunction("subscribe_to_processed_blocks").returns(0);
    t.mockCFunction("subscribe_to_lib_blocks").returns(1);

    LOGOS_ASSERT_FALSE(module.start(tmpDir.filePath("config.json"), "").success);
}

LOGOS_TEST(start_restricts_the_keystore_to_its_owner) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const fs::path keystore = tmpDir.path / "keystore.yaml";
    writeFile(keystore, "");
    fs::permissions(keystore, static_cast<fs::perms>(0644));

    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);
    LOGOS_ASSERT_TRUE(fs::status(keystore).permissions() == static_cast<fs::perms>(0600));
    delete module;
}

LOGOS_TEST(start_returns_1_when_already_running) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    LOGOS_ASSERT_FALSE(module->start("/tmp/config.json", "").success);
    delete module;
}

LOGOS_TEST(stop_succeeds_with_running_node) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    LOGOS_ASSERT_TRUE(module->stop().success);
    LOGOS_ASSERT(t.cFunctionCalled("shutdown_node"));
    delete module;
}

// ============================================================================
// Input validation (requires running node)
// ============================================================================

// wallet_get_balance validation

LOGOS_TEST(wallet_get_balance_rejects_short_hex) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_get_balance("abcd", std::nullopt);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "64 hex"));
    delete module;
}

LOGOS_TEST(wallet_get_balance_rejects_long_hex) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_get_balance(std::string(66, 'a'), std::nullopt);
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

LOGOS_TEST(wallet_get_balance_rejects_invalid_chars) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    std::string hex = std::string(62, 'a') + "zz";
    StdLogosResult result = module->wallet_get_balance(hex, std::nullopt);
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

// wallet_transfer_funds validation

LOGOS_TEST(wallet_transfer_funds_rejects_invalid_amount) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "not_a_number", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Invalid amount"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_rejects_invalid_change_key) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_transfer_funds("bad", {VALID_HEX}, VALID_HEX, "100", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "change_public_key"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_rejects_invalid_recipient) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, "short", "100", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "recipient_address"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_rejects_empty_senders) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {}, VALID_HEX, "100", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "sender"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_rejects_invalid_sender_address) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {"bad_addr"}, VALID_HEX, "100", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "sender"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_rejects_invalid_optional_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "100", "bad_tip");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "tip"));
    delete module;
}

// blend_join_as_core_node validation

LOGOS_TEST(blend_join_rejects_empty_locator) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->blend_join_as_core_node("", VALID_HEX);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "locator"));
    delete module;
}

LOGOS_TEST(blend_join_rejects_invalid_service_note_id) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->blend_join_as_core_node("locator1", "short");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "service_note_id"));
    delete module;
}

// get_block / get_transaction validation

LOGOS_TEST(get_block_rejects_invalid_hex) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->get_block("tooshort");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "64 hex"));
    delete module;
}

LOGOS_TEST(get_transaction_rejects_invalid_hex) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->get_transaction("bad");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "64 hex"));
    delete module;
}

LOGOS_TEST(get_block_events_rejects_invalid_hex) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->get_block_events("tooshort");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "64 hex"));
    delete module;
}

LOGOS_TEST(get_channel_state_rejects_invalid_hex) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->get_channel_state("bad");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "channel_id"));
    delete module;
}

// ============================================================================
// 0x prefix handling
// ============================================================================

LOGOS_TEST(wallet_get_balance_accepts_0x_prefix) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_balance_value").returns(42);
    t.mockCFunction("get_balance_error").returns(0);

    StdLogosResult result = module->wallet_get_balance(VALID_HEX_WITH_PREFIX, std::nullopt);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("42"));
    delete module;
}

// ============================================================================
// Success paths (requires running node + mocked C functions)
// ============================================================================

// Wallet

LOGOS_TEST(wallet_get_balance_returns_balance_string) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_balance_value").returns(1000);
    t.mockCFunction("get_balance_error").returns(0);

    StdLogosResult result = module->wallet_get_balance(VALID_HEX, std::nullopt);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("1000"));
    LOGOS_ASSERT(t.cFunctionCalled("get_balance"));
    delete module;
}

LOGOS_TEST(wallet_get_balance_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_balance_error").returns(1);

    StdLogosResult result = module->wallet_get_balance(VALID_HEX, std::nullopt);
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

// The mock records the tip handed to the FFI (see mock_logos_blockchain.cpp).
extern std::string g_lastOptionalTip;

LOGOS_TEST(wallet_get_balance_forwards_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_balance_error").returns(0);

    LOGOS_ASSERT_TRUE(module->wallet_get_balance(VALID_HEX, std::nullopt).success);
    LOGOS_ASSERT_EQ(g_lastOptionalTip, std::string("<null>"));

    LOGOS_ASSERT_TRUE(module->wallet_get_balance(VALID_HEX, "").success);
    LOGOS_ASSERT_EQ(g_lastOptionalTip, std::string("<null>"));

    LOGOS_ASSERT_TRUE(module->wallet_get_balance(VALID_HEX, std::string(64, 'a')).success);
    LOGOS_ASSERT_EQ(g_lastOptionalTip, std::string(32, static_cast<char>(0xAA)));
    delete module;
}

LOGOS_TEST(wallet_get_balance_rejects_invalid_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_get_balance(VALID_HEX, "abcd");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Invalid optional tip"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_returns_tx_hash) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("transfer_funds_error").returns(0);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "500", "");
    LOGOS_ASSERT_TRUE(result.success);
    std::string hash = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(hash.length()), 64);
    LOGOS_ASSERT_TRUE(contains(hash.substr(0, 2), "ab"));
    LOGOS_ASSERT(t.cFunctionCalled("transfer_funds"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_with_optional_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("transfer_funds_error").returns(0);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "100", VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(static_cast<int>(result.value.get<std::string>().length()), 64);
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("transfer_funds_error").returns(1);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "100", "");
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

LOGOS_TEST(leader_claim_returns_tx_hash) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("leader_claim_error").returns(0);

    StdLogosResult result = module->leader_claim();
    LOGOS_ASSERT_TRUE(result.success);
    std::string hash = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(hash.length()), 64);
    LOGOS_ASSERT_TRUE(hash.substr(0, 2) == "ef");
    LOGOS_ASSERT(t.cFunctionCalled("leader_claim"));
    delete module;
}

LOGOS_TEST(leader_claim_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("leader_claim_error").returns(1);

    StdLogosResult result = module->leader_claim();
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

LOGOS_TEST(channel_deposit_returns_tx_hash) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("channel_deposit_error").returns(0);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "500", "", "");
    LOGOS_ASSERT_TRUE(result.success);
    std::string hash = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(hash.length()), 64);
    LOGOS_ASSERT_TRUE(hash.substr(0, 2) == "bc");
    LOGOS_ASSERT(t.cFunctionCalled("channel_deposit"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_metadata_and_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("channel_deposit_error").returns(0);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "100", "deadbeef", VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(static_cast<int>(result.value.get<std::string>().length()), 64);
    delete module;
}

LOGOS_TEST(channel_deposit_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("channel_deposit_error").returns(1);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "100", "", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(channel_deposit_rejects_invalid_amount) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "not_a_number", "", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "amount"));
    delete module;
}

LOGOS_TEST(channel_deposit_rejects_zero_amount) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "0", "", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "amount"));
    delete module;
}

LOGOS_TEST(channel_deposit_rejects_invalid_channel_id) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit("bad", VALID_HEX, "100", "", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "channel_id"));
    delete module;
}

LOGOS_TEST(channel_deposit_rejects_invalid_funding_key) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit(VALID_HEX, "short", "100", "", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "funding_public_key"));
    delete module;
}

LOGOS_TEST(channel_deposit_rejects_invalid_metadata) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "100", "xyz", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "metadata"));
    delete module;
}

LOGOS_TEST(channel_deposit_rejects_invalid_optional_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit(VALID_HEX, VALID_HEX, "100", "", "bad_tip");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "tip"));
    delete module;
}

LOGOS_TEST(wallet_get_notes_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_wallet_notes_error").returns(0);
    t.mockCFunction("get_wallet_notes_count").returns(2);

    StdLogosResult result = module->wallet_get_notes(VALID_HEX, "");
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"tip\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"notes\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"value\":\"100\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"value\":\"200\""));
    LOGOS_ASSERT(t.cFunctionCalled("get_wallet_notes"));
    LOGOS_ASSERT(t.cFunctionCalled("free_wallet_notes"));
    delete module;
}

LOGOS_TEST(wallet_get_notes_returns_empty_notes_array) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_wallet_notes_error").returns(0);
    t.mockCFunction("get_wallet_notes_count").returns(0);

    StdLogosResult result = module->wallet_get_notes(VALID_HEX, "");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "\"notes\":[]"));
    delete module;
}

LOGOS_TEST(wallet_get_notes_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_wallet_notes_error").returns(1);

    StdLogosResult result = module->wallet_get_notes(VALID_HEX, "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(wallet_get_notes_rejects_invalid_address) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_get_notes("bad", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "wallet address"));
    delete module;
}

LOGOS_TEST(wallet_get_leader_aged_notes_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_leader_aged_notes_error").returns(0);
    t.mockCFunction("get_leader_aged_notes_count").returns(2);

    StdLogosResult result = module->wallet_get_leader_aged_notes("");
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"tip\":\"" + std::string(64, 'f') + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"value\":\"100\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"value\":\"200\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"public_key\":\"" + std::string(64, 'a') + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"public_key\":\"" + std::string(64, 'b') + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"total_value\":\"300\""));
    LOGOS_ASSERT(t.cFunctionCalled("get_leader_aged_notes"));
    LOGOS_ASSERT(t.cFunctionCalled("free_leader_aged_notes"));
    delete module;
}

LOGOS_TEST(wallet_get_leader_aged_notes_returns_empty_notes_array) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_leader_aged_notes_error").returns(0);
    t.mockCFunction("get_leader_aged_notes_count").returns(0);

    StdLogosResult result = module->wallet_get_leader_aged_notes("");
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"notes\":[]"));
    LOGOS_ASSERT_TRUE(contains(json, "\"total_value\":\"0\""));
    delete module;
}

LOGOS_TEST(wallet_get_leader_aged_notes_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_leader_aged_notes_error").returns(1);

    StdLogosResult result = module->wallet_get_leader_aged_notes("");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(wallet_get_leader_aged_notes_rejects_invalid_optional_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_get_leader_aged_notes("bad");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "optional tip"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("get_leader_aged_notes"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_notes_returns_tx_hash) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("channel_deposit_with_notes_error").returns(0);

    StdLogosResult result = module->channel_deposit_with_notes(
        VALID_HEX, {VALID_HEX}, "deadbeef", VALID_HEX, {VALID_HEX}, "1000", "");
    LOGOS_ASSERT_TRUE(result.success);
    std::string hash = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(hash.length()), 64);
    LOGOS_ASSERT_TRUE(hash.substr(0, 2) == "de");
    LOGOS_ASSERT(t.cFunctionCalled("channel_deposit_with_notes"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_notes_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("channel_deposit_with_notes_error").returns(1);

    StdLogosResult result = module->channel_deposit_with_notes(
        VALID_HEX, {VALID_HEX}, "", VALID_HEX, {VALID_HEX}, "0", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_notes_rejects_empty_notes) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit_with_notes(
        VALID_HEX, {}, "", VALID_HEX, {VALID_HEX}, "0", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "input note"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_notes_rejects_invalid_note_id) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit_with_notes(
        VALID_HEX, {"bad"}, "", VALID_HEX, {VALID_HEX}, "0", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "input note id"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_notes_rejects_empty_funding_keys) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit_with_notes(
        VALID_HEX, {VALID_HEX}, "", VALID_HEX, {}, "0", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "funding public key"));
    delete module;
}

LOGOS_TEST(channel_deposit_with_notes_rejects_invalid_max_tx_fee) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->channel_deposit_with_notes(
        VALID_HEX, {VALID_HEX}, "", VALID_HEX, {VALID_HEX}, "not_a_number", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "max_tx_fee"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_single_sender_via_vector) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("transfer_funds_error").returns(0);

    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, {VALID_HEX}, VALID_HEX, "100", "");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT(t.cFunctionCalled("transfer_funds"));
    delete module;
}

LOGOS_TEST(wallet_transfer_funds_multiple_senders) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("transfer_funds_error").returns(0);

    std::vector<std::string> senders = {VALID_HEX, std::string(64, 'b')};
    StdLogosResult result = module->wallet_transfer_funds(VALID_HEX, senders, VALID_HEX, "200", "");
    LOGOS_ASSERT_TRUE(result.success);
    delete module;
}

LOGOS_TEST(wallet_get_known_addresses_returns_addresses) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_known_addresses_error").returns(0);
    t.mockCFunction("get_known_addresses_count").returns(2);

    StdLogosResult result = module->wallet_get_known_addresses();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(static_cast<int>(result.value.size()), 2);
    // Mock fills addr0 with 0x11 -> hex "1111...11", addr1 with 0x22 -> "2222...22"
    LOGOS_ASSERT_EQ(result.value[0].get<std::string>(), std::string(64, '1'));
    LOGOS_ASSERT_EQ(result.value[1].get<std::string>(), std::string(64, '2'));
    LOGOS_ASSERT(t.cFunctionCalled("get_known_addresses"));
    LOGOS_ASSERT(t.cFunctionCalled("free_known_addresses"));
    delete module;
}

LOGOS_TEST(wallet_get_known_addresses_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_known_addresses_error").returns(1);

    StdLogosResult result = module->wallet_get_known_addresses();
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

LOGOS_TEST(wallet_get_claimable_vouchers_returns_json) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_claimable_vouchers_error").returns(0);
    t.mockCFunction("get_claimable_vouchers_count").returns(2);

    StdLogosResult result = module->wallet_get_claimable_vouchers(std::nullopt);
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"vouchers\""));
    LOGOS_ASSERT_TRUE(contains(json, std::string(64, 'a')));
    LOGOS_ASSERT_TRUE(contains(json, std::string(64, '1')));
    LOGOS_ASSERT_TRUE(contains(json, "20202020"));
    LOGOS_ASSERT(t.cFunctionCalled("get_claimable_vouchers"));
    LOGOS_ASSERT(t.cFunctionCalled("free_claimable_vouchers"));
    delete module;
}

LOGOS_TEST(wallet_get_claimable_vouchers_reports_rewards) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_claimable_vouchers_error").returns(0);
    t.mockCFunction("get_claimable_vouchers_count").returns(3);
    t.mockCFunction("claimable_vouchers_reward_amount").returns(250);

    StdLogosResult result = module->wallet_get_claimable_vouchers(std::nullopt);
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"reward_amount\":\"250\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"total_claimable\":\"750\""));
    delete module;
}

LOGOS_TEST(wallet_get_claimable_vouchers_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_claimable_vouchers_error").returns(1);

    StdLogosResult result = module->wallet_get_claimable_vouchers(std::nullopt);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(wallet_get_claimable_vouchers_forwards_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_claimable_vouchers_error").returns(0);
    t.mockCFunction("get_claimable_vouchers_count").returns(0);

    LOGOS_ASSERT_TRUE(module->wallet_get_claimable_vouchers(std::nullopt).success);
    LOGOS_ASSERT_EQ(g_lastOptionalTip, std::string("<null>"));

    LOGOS_ASSERT_TRUE(module->wallet_get_claimable_vouchers("").success);
    LOGOS_ASSERT_EQ(g_lastOptionalTip, std::string("<null>"));

    LOGOS_ASSERT_TRUE(module->wallet_get_claimable_vouchers(std::string(64, 'a')).success);
    LOGOS_ASSERT_EQ(g_lastOptionalTip, std::string(32, static_cast<char>(0xAA)));
    delete module;
}

LOGOS_TEST(wallet_get_claimable_vouchers_rejects_invalid_tip) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->wallet_get_claimable_vouchers("abcd");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Invalid optional tip"));
    delete module;
}

LOGOS_TEST(wallet_fund_tx_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("wallet_fund_tx").returns(R"({"mantle_tx":{"ops":[]}})");
    t.mockCFunction("wallet_fund_tx_error").returns(0);

    StdLogosResult result = module->wallet_fund_tx(R"({"tx":{},"funding_keys":[]})");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "mantle_tx"));
    LOGOS_ASSERT(t.cFunctionCalled("wallet_fund_tx"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(wallet_fund_tx_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("wallet_fund_tx_error").returns(1);

    StdLogosResult result = module->wallet_fund_tx("{}");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

// Transactions

LOGOS_TEST(submit_signed_transaction_returns_tx_hash) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("submit_signed_transaction_error").returns(0);

    StdLogosResult result = module->submit_signed_transaction("{}");
    LOGOS_ASSERT_TRUE(result.success);
    // Mock fills hash with 0xFA -> hex "fafa...fa" (64 chars)
    std::string hash = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(hash.length()), 64);
    LOGOS_ASSERT_TRUE(hash.substr(0, 2) == "fa");
    LOGOS_ASSERT(t.cFunctionCalled("submit_signed_transaction"));
    delete module;
}

LOGOS_TEST(submit_signed_transaction_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("submit_signed_transaction_error").returns(1);

    StdLogosResult result = module->submit_signed_transaction("{}");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

// Channel state

LOGOS_TEST(get_channel_state_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_channel_state").returns(R"({"tip":"abc","inscriptions":[]})");
    t.mockCFunction("get_channel_state_error").returns(0);

    StdLogosResult result = module->get_channel_state(VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "inscriptions"));
    LOGOS_ASSERT(t.cFunctionCalled("get_channel_state"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(get_channel_state_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_channel_state_error").returns(1);

    StdLogosResult result = module->get_channel_state(VALID_HEX);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

// Blend

LOGOS_TEST(blend_join_as_core_node_returns_declaration_id) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_join_as_core_node_error").returns(0);

    StdLogosResult result = module->blend_join_as_core_node("locator1", VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    // Mock fills hash with 0xCD -> hex "cdcd...cd" (64 chars)
    std::string declarationId = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(declarationId.length()), 64);
    LOGOS_ASSERT_TRUE(declarationId.substr(0, 2) == "cd");
    LOGOS_ASSERT(t.cFunctionCalled("blend_join_as_core_node"));
    delete module;
}

LOGOS_TEST(blend_join_as_core_node_lets_the_node_pick_the_note_when_none_is_given) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_join_as_core_node_error").returns(0);

    StdLogosResult result = module->blend_join_as_core_node("locator1", "");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT(t.cFunctionCalled("blend_join_as_core_node_without_note"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("blend_join_as_core_node"));
    delete module;
}

LOGOS_TEST(blend_join_as_core_node_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_join_as_core_node_error").returns(1);

    StdLogosResult result = module->blend_join_as_core_node("locator1", VALID_HEX);
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

LOGOS_TEST(blend_info_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_info").returns(R"({"membership_size":3})");
    t.mockCFunction("blend_info_error").returns(0);

    StdLogosResult result = module->blend_info();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "membership_size"));
    LOGOS_ASSERT(t.cFunctionCalled("blend_info"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(blend_info_returns_null_when_not_joined) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    // The node serializes `None` as JSON null when it has not joined as a core node.
    t.mockCFunction("blend_info").returns("null");
    t.mockCFunction("blend_info_error").returns(0);

    StdLogosResult result = module->blend_info();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("null"));
    delete module;
}

LOGOS_TEST(blend_info_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_info_error").returns(1);

    StdLogosResult result = module->blend_info();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(blend_requirements_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_requirements_error").returns(0);

    StdLogosResult result = module->blend_requirements();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"minimum_stake\":\"1000000000\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"declaration_activation_delay_epochs\":2"));
    LOGOS_ASSERT_TRUE(contains(json, "\"withdrawal_unlock_delay_epochs\":3"));
    LOGOS_ASSERT_TRUE(contains(json, "\"inactivity_timeout_epochs\":2"));
    LOGOS_ASSERT_TRUE(contains(json, "\"minimum_network_size_for_rewards\":32"));
    LOGOS_ASSERT(t.cFunctionCalled("blend_requirements"));
    delete module;
}

LOGOS_TEST(blend_requirements_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_requirements_error").returns(1);

    StdLogosResult result = module->blend_requirements();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(blend_withdraw_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_withdraw_error").returns(0);
    t.mockCFunction("blend_withdraw_unlocks_at_epoch").returns(7);

    StdLogosResult result = module->blend_withdraw();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    std::string tx_hash;
    for (int i = 0; i < 32; ++i) tx_hash += "bb";
    LOGOS_ASSERT_TRUE(contains(json, "\"tx_hash\":\"" + tx_hash + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"unlocks_at_epoch\":7"));
    LOGOS_ASSERT(t.cFunctionCalled("blend_withdraw"));
    delete module;
}

LOGOS_TEST(blend_withdraw_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_withdraw_error").returns(1);

    StdLogosResult result = module->blend_withdraw();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(blend_rewards_returns_estimate) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_rewards_error").returns(0);
    t.mockCFunction("blend_rewards_has_estimate").returns(1);

    StdLogosResult result = module->blend_rewards();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    std::string zk_id;
    for (int i = 0; i < 32; ++i) zk_id += "cc";
    LOGOS_ASSERT_TRUE(contains(json, "\"zk_id\":\"" + zk_id + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"activity_epoch\":4"));
    LOGOS_ASSERT_TRUE(contains(json, "\"pool\":\"1500\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"network\":{\"proofs\":4,\"size\":5}"));
    LOGOS_ASSERT_TRUE(contains(json, "\"in_activity_epoch\":true"));
    LOGOS_ASSERT_TRUE(contains(json, "\"did_submit_proof\":true"));
    LOGOS_ASSERT_TRUE(contains(json, "\"is_premium\":true"));
    LOGOS_ASSERT_TRUE(contains(json, "\"estimated_reward\":\"600\""));
    delete module;
}

LOGOS_TEST(blend_rewards_reports_null_estimate_when_nothing_is_paid_out) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_rewards_error").returns(0);

    StdLogosResult result = module->blend_rewards();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "\"estimate\":null"));
    delete module;
}

LOGOS_TEST(blend_rewards_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_rewards_error").returns(1);

    StdLogosResult result = module->blend_rewards();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(blend_status_reports_a_core_node) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_status_error").returns(0);
    t.mockCFunction("blend_status_is_core").returns(1);
    t.mockCFunction("blend_status_declaration_state").returns(static_cast<int>(DeclarationState_Active));

    StdLogosResult result = module->blend_status();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    std::string declaration_id;
    for (int i = 0; i < 32; ++i) declaration_id += "d0";
    LOGOS_ASSERT_TRUE(
        contains(json, "\"core\":{\"epoch_peers\":{\"healthy\":3,\"total\":4},\"tokens_collected_in_current_epoch\":12}"));
    LOGOS_ASSERT_TRUE(contains(json, "\"declaration_state\":\"active\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"current_epoch\":9"));
    LOGOS_ASSERT_TRUE(contains(json, "\"id\":\"" + declaration_id + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"locators\":[\"/ip4/1.2.3.4/udp/3000/quic-v1\"]"));
    LOGOS_ASSERT_TRUE(contains(json, "\"created_epoch\":5"));
    LOGOS_ASSERT_TRUE(contains(json, "\"first_epoch_in_snapshot\":7"));
    LOGOS_ASSERT_TRUE(contains(json, "\"withdraw_at\":null"));
    LOGOS_ASSERT_TRUE(contains(json, "\"activity_epoch\":8"));
    LOGOS_ASSERT_TRUE(contains(json, "\"proof_state\":{\"kind\":\"failed\",\"reason\":\"mempool_rejected\"}"));
    LOGOS_ASSERT_TRUE(contains(json, "\"last_active_epoch\":7"));
    LOGOS_ASSERT_TRUE(contains(json, "\"last_fee\":\"25\""));
    LOGOS_ASSERT(t.cFunctionCalled("free_blend_status"));
    delete module;
}

LOGOS_TEST(blend_status_reports_an_undeclared_edge_node) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_status_error").returns(0);

    StdLogosResult result = module->blend_status();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"core\":null"));
    LOGOS_ASSERT_TRUE(contains(json, "\"declaration_state\":\"not_declared\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"declaration\":null"));
    LOGOS_ASSERT_TRUE(contains(json, "\"activity\":null"));
    delete module;
}

LOGOS_TEST(blend_status_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("blend_status_error").returns(1);

    StdLogosResult result = module->blend_status();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("free_blend_status"));
    delete module;
}

// Chain

LOGOS_TEST(get_chain_id_returns_chain_id_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_chain_id").returns("logos-devnet");
    t.mockCFunction("get_chain_id_error").returns(0);

    StdLogosResult result = module->get_chain_id();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("logos-devnet"));
    LOGOS_ASSERT(t.cFunctionCalled("get_chain_id"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(get_chain_id_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_chain_id_error").returns(1);

    StdLogosResult result = module->get_chain_id();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(get_fork_digest_returns_fork_digest_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_fork_digest").returns("abababababababababababababababababababababababababababababababab");
    t.mockCFunction("get_fork_digest_error").returns(0);

    StdLogosResult result = module->get_fork_digest();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("abababababababababababababababababababababababababababababababab"));
    LOGOS_ASSERT(t.cFunctionCalled("get_fork_digest"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(get_fork_digest_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_fork_digest_error").returns(1);

    StdLogosResult result = module->get_fork_digest();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    LOGOS_ASSERT(t.cFunctionCalled("free_operation_status"));
    delete module;
}

// Metrics

LOGOS_TEST(collect_open_metrics_text_returns_document_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    const std::string document = "# TYPE cryptarchia_height gauge\ncryptarchia_height 42\n# EOF\n";
    t.mockCFunction("get_open_metrics").returns(document.c_str());
    t.mockCFunction("get_open_metrics_error").returns(0);

    LOGOS_ASSERT_EQ(module->collectOpenMetricsText(), document);
    LOGOS_ASSERT(t.cFunctionCalled("get_open_metrics"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(collect_open_metrics_text_returns_empty_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_open_metrics_error").returns(1);

    LOGOS_ASSERT_TRUE(module->collectOpenMetricsText().empty());
    delete module;
}

// Version

LOGOS_TEST(get_build_version_info_returns_json_without_node) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    const std::string json = R"({"version":"0.3.0","commit":"abc1234","tag":null,"target":"x86_64-unknown-linux-gnu","profile":"release","rustc":"1.99.0"})";
    t.mockCFunction("get_build_version_info").returns(json.c_str());
    t.mockCFunction("get_build_version_info_error").returns(0);

    StdLogosResult result = module.get_build_version_info();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), json);
    LOGOS_ASSERT(t.cFunctionCalled("get_build_version_info"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
}

LOGOS_TEST(get_build_version_info_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("get_build_version_info_error").returns(1);

    StdLogosResult result = module.get_build_version_info();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
}

// Network

LOGOS_TEST(get_network_info_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_network_info_error").returns(0);
    t.mockCFunction("network_n_peers").returns(3);
    t.mockCFunction("network_n_connections").returns(4);
    t.mockCFunction("network_n_pending_connections").returns(1);
    t.mockCFunction("network_n_discovered_peers").returns(9);

    StdLogosResult result = module->get_network_info();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"n_peers\":3"));
    LOGOS_ASSERT_TRUE(contains(json, "\"n_connections\":4"));
    LOGOS_ASSERT_TRUE(contains(json, "\"n_pending_connections\":1"));
    LOGOS_ASSERT_TRUE(contains(json, "\"n_discovered_peers\":9"));
    LOGOS_ASSERT(t.cFunctionCalled("get_network_info"));
    delete module;
}

LOGOS_TEST(get_network_info_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_network_info_error").returns(1);

    StdLogosResult result = module->get_network_info();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

// Explorer

LOGOS_TEST(get_block_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_block").returns(R"({"slot":42,"data":"test"})");
    t.mockCFunction("get_block_error").returns(0);

    StdLogosResult result = module->get_block(VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "slot"));
    LOGOS_ASSERT_TRUE(contains(json, "42"));
    LOGOS_ASSERT(t.cFunctionCalled("get_block"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(get_block_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_block_error").returns(1);

    StdLogosResult result = module->get_block(VALID_HEX);
    LOGOS_ASSERT_FALSE(result.success);
    delete module;
}

LOGOS_TEST(get_blocks_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_blocks").returns(R"([{"slot":1},{"slot":2}])");
    t.mockCFunction("get_blocks_error").returns(0);

    StdLogosResult result = module->get_blocks(1, 10);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "slot"));
    LOGOS_ASSERT(t.cFunctionCalled("get_blocks"));
    delete module;
}

LOGOS_TEST(get_blocks_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_blocks_error").returns(1);

    LOGOS_ASSERT_FALSE(module->get_blocks(0, 10).success);
    delete module;
}

LOGOS_TEST(get_transaction_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_transaction").returns(R"({"hash":"abc","status":"confirmed"})");
    t.mockCFunction("get_transaction_error").returns(0);

    StdLogosResult result = module->get_transaction(VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "confirmed"));
    LOGOS_ASSERT(t.cFunctionCalled("get_transaction"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(get_transaction_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_transaction_error").returns(1);

    LOGOS_ASSERT_FALSE(module->get_transaction(VALID_HEX).success);
    delete module;
}

// Cryptarchia

LOGOS_TEST(get_cryptarchia_info_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_cryptarchia_info_error").returns(0);
    t.mockCFunction("cryptarchia_lib_slot").returns(90);
    t.mockCFunction("cryptarchia_slot").returns(100);
    t.mockCFunction("cryptarchia_height").returns(50);
    t.mockCFunction("cryptarchia_mode").returns(1); // Online

    StdLogosResult result = module->get_cryptarchia_info();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "slot"));
    LOGOS_ASSERT_TRUE(contains(json, "100"));
    LOGOS_ASSERT_TRUE(contains(json, "height"));
    LOGOS_ASSERT_TRUE(contains(json, "50"));
    LOGOS_ASSERT_TRUE(contains(json, "Online"));
    LOGOS_ASSERT_TRUE(contains(json, "lib"));
    LOGOS_ASSERT_TRUE(contains(json, "tip"));
    LOGOS_ASSERT_TRUE(contains(json, "\"lib_slot\":90"));
    LOGOS_ASSERT(t.cFunctionCalled("get_cryptarchia_info"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cryptarchia_info"));
    delete module;
}

LOGOS_TEST(get_cryptarchia_info_not_started_mode) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_cryptarchia_info_error").returns(0);
    t.mockCFunction("cryptarchia_mode").returns(2); // NotStarted

    StdLogosResult result = module->get_cryptarchia_info();
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "NotStarted"));
    delete module;
}

LOGOS_TEST(get_cryptarchia_info_bootstrapping_mode) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_cryptarchia_info_error").returns(0);
    t.mockCFunction("cryptarchia_mode").returns(0); // Bootstrapping

    StdLogosResult result = module->get_cryptarchia_info();
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "Bootstrapping"));
    delete module;
}

LOGOS_TEST(get_cryptarchia_info_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_cryptarchia_info_error").returns(1);

    LOGOS_ASSERT_FALSE(module->get_cryptarchia_info().success);
    delete module;
}

LOGOS_TEST(get_block_events_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_block_events").returns(R"([{"type":"inscription"}])");
    t.mockCFunction("get_block_events_error").returns(0);

    StdLogosResult result = module->get_block_events(VALID_HEX);
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "inscription"));
    LOGOS_ASSERT(t.cFunctionCalled("get_block_events"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
    delete module;
}

LOGOS_TEST(get_block_events_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_block_events_error").returns(1);

    LOGOS_ASSERT_FALSE(module->get_block_events(VALID_HEX).success);
    delete module;
}

// Time

LOGOS_TEST(get_time_info_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_time_info_error").returns(0);
    t.mockCFunction("time_slot_duration_ms").returns(2000);
    t.mockCFunction("time_slots_per_epoch").returns(100);
    t.mockCFunction("time_genesis_time_unix").returns(1700000000);
    t.mockCFunction("time_current_slot").returns(1234);
    t.mockCFunction("time_current_epoch").returns(7);

    StdLogosResult result = module->get_time_info();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"era_timings\":{\"0\":{\"slot_duration_ms\":2000,\"slots_per_epoch\":100}}"));
    LOGOS_ASSERT_TRUE(contains(json, "\"genesis_time\":\"2023-11-14T22:13:20Z\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"current_slot\":1234"));
    LOGOS_ASSERT_TRUE(contains(json, "\"current_epoch\":7"));
    LOGOS_ASSERT(t.cFunctionCalled("get_time_info"));
    LOGOS_ASSERT(t.cFunctionCalled("free_time_info"));
    delete module;
}

LOGOS_TEST(get_time_info_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("get_time_info_error").returns(1);

    LOGOS_ASSERT_FALSE(module->get_time_info().success);
    delete module;
}

// ============================================================================
// PoW
// ============================================================================

LOGOS_TEST(pow_start_mining_succeeds) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_start_mining_error").returns(0);

    LOGOS_ASSERT_TRUE(module->pow_start_mining().success);
    LOGOS_ASSERT(t.cFunctionCalled("pow_start_mining"));
    delete module;
}

LOGOS_TEST(pow_start_mining_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_start_mining_error").returns(1);

    LOGOS_ASSERT_FALSE(module->pow_start_mining().success);
    delete module;
}

LOGOS_TEST(pow_stop_mining_succeeds) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_stop_mining_error").returns(0);

    LOGOS_ASSERT_TRUE(module->pow_stop_mining().success);
    LOGOS_ASSERT(t.cFunctionCalled("pow_stop_mining"));
    delete module;
}

LOGOS_TEST(pow_stop_mining_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_stop_mining_error").returns(1);

    LOGOS_ASSERT_FALSE(module->pow_stop_mining().success);
    delete module;
}

LOGOS_TEST(pow_start_auto_claim_succeeds) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_start_auto_claim_error").returns(0);

    LOGOS_ASSERT_TRUE(module->pow_start_auto_claim().success);
    LOGOS_ASSERT(t.cFunctionCalled("pow_start_auto_claim"));
    delete module;
}

LOGOS_TEST(pow_start_auto_claim_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_start_auto_claim_error").returns(1);

    LOGOS_ASSERT_FALSE(module->pow_start_auto_claim().success);
    delete module;
}

LOGOS_TEST(pow_stop_auto_claim_succeeds) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_stop_auto_claim_error").returns(0);

    LOGOS_ASSERT_TRUE(module->pow_stop_auto_claim().success);
    LOGOS_ASSERT(t.cFunctionCalled("pow_stop_auto_claim"));
    delete module;
}

LOGOS_TEST(pow_stop_auto_claim_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_stop_auto_claim_error").returns(1);

    LOGOS_ASSERT_FALSE(module->pow_stop_auto_claim().success);
    delete module;
}

LOGOS_TEST(pow_claim_returns_tx_hash_on_success) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claim_error").returns(0);

    StdLogosResult result = module->pow_claim("");
    LOGOS_ASSERT_TRUE(result.success);
    // Mock fills the hash with 0xCD -> hex "cdcd...cd".
    std::string hash = result.value.get<std::string>();
    LOGOS_ASSERT_EQ(static_cast<int>(hash.length()), 64);
    LOGOS_ASSERT_TRUE(hash.substr(0, 2) == "cd");
    LOGOS_ASSERT(t.cFunctionCalled("pow_claim"));
    delete module;
}

// The mock records the claim address handed to the FFI (see mock_logos_blockchain.cpp).
extern std::string g_lastPowClaimAddress;

LOGOS_TEST(pow_claim_with_empty_address_passes_null) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claim_error").returns(0);
    g_lastPowClaimAddress.clear();

    LOGOS_ASSERT_TRUE(module->pow_claim("").success);
    LOGOS_ASSERT_EQ(g_lastPowClaimAddress, std::string("<null>"));
    delete module;
}

LOGOS_TEST(pow_claim_forwards_claim_address) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claim_error").returns(0);
    g_lastPowClaimAddress.clear();

    LOGOS_ASSERT_TRUE(module->pow_claim(std::string(64, 'a')).success);
    LOGOS_ASSERT_EQ(g_lastPowClaimAddress, std::string(32, static_cast<char>(0xAA)));
    delete module;
}

LOGOS_TEST(pow_claim_rejects_invalid_claim_address) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claim_error").returns(0);
    g_lastPowClaimAddress.clear();

    StdLogosResult result = module->pow_claim("deadbeef");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Invalid claim address"));
    // The FFI must not be reached when the address fails to parse.
    LOGOS_ASSERT_TRUE(g_lastPowClaimAddress.empty());
    delete module;
}

LOGOS_TEST(pow_claim_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claim_error").returns(1);

    StdLogosResult result = module->pow_claim("");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(pow_claimable_rewards_returns_json) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claimable_rewards_error").returns(0);
    t.mockCFunction("pow_claimable_rewards_count").returns(2);

    StdLogosResult result = module->pow_claimable_rewards();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    // Mock reports `count` tickets expiring in 100, 101, ... slots.
    LOGOS_ASSERT_TRUE(contains(json, "\"claimable_tickets\":2"));
    LOGOS_ASSERT_TRUE(contains(json, "[100,101]"));
    LOGOS_ASSERT(t.cFunctionCalled("pow_claimable_rewards"));
    LOGOS_ASSERT(t.cFunctionCalled("free_pow_claimable_rewards"));
    delete module;
}

LOGOS_TEST(pow_claimable_rewards_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_claimable_rewards_error").returns(1);

    StdLogosResult result = module->pow_claimable_rewards();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(pow_status_returns_json) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_status_error").returns(0);
    t.mockCFunction("pow_status_is_mining").returns(1);
    t.mockCFunction("pow_status_are_rewards_enabled").returns(1);
    t.mockCFunction("pow_status_is_auto_claim_armed").returns(1);
    t.mockCFunction("pow_status_tick").returns(300);
    t.mockCFunction("pow_status_targets_count").returns(2);

    StdLogosResult result = module->pow_status();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"is_mining\":true"));
    LOGOS_ASSERT_TRUE(contains(json, "\"are_rewards_enabled\":true"));
    LOGOS_ASSERT_TRUE(contains(json, "\"is_armed\":true"));
    // The tick unit defaults to seconds unless the mock is told otherwise.
    LOGOS_ASSERT_TRUE(contains(json, "\"tick\":{\"unit\":\"seconds\",\"value\":300}"));
    // Mock target i is keyed by 0xA0 + i, wants 1000 + i and holds 10 + i.
    std::string first_key;
    for (int i = 0; i < 32; ++i) first_key += "a0";
    LOGOS_ASSERT_TRUE(contains(json, "\"public_key\":\"" + first_key + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"threshold\":\"1000\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"balance\":\"10\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"threshold\":\"1001\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"balance\":\"11\""));
    LOGOS_ASSERT(t.cFunctionCalled("pow_status"));
    LOGOS_ASSERT(t.cFunctionCalled("free_pow_status"));
    delete module;
}

LOGOS_TEST(pow_status_reports_slot_ticks_and_unreadable_balances) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_status_error").returns(0);
    t.mockCFunction("pow_status_tick").returns(10);
    t.mockCFunction("pow_status_tick_in_slots").returns(1);
    t.mockCFunction("pow_status_targets_count").returns(1);
    t.mockCFunction("pow_status_balance_unreadable").returns(1);

    StdLogosResult result = module->pow_status();
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"tick\":{\"unit\":\"slots\",\"value\":10}"));
    // An unreadable wallet is reported as a null balance, not as zero.
    LOGOS_ASSERT_TRUE(contains(json, "\"balance\":null"));
    LOGOS_ASSERT_TRUE(contains(json, "\"is_mining\":false"));
    delete module;
}

LOGOS_TEST(pow_status_reports_no_targets_when_auto_claim_is_unconfigured) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_status_error").returns(0);
    t.mockCFunction("pow_status_targets_count").returns(0);

    StdLogosResult result = module->pow_status();
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.value.get<std::string>(), "\"targets\":[]"));
    delete module;
}

LOGOS_TEST(pow_status_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_status_error").returns(1);

    StdLogosResult result = module->pow_status();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "mock error"));
    delete module;
}

LOGOS_TEST(pow_set_mining_settings_succeeds) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_set_mining_settings_error").returns(0);

    LOGOS_ASSERT_TRUE(module->pow_set_mining_settings("{}").success);
    LOGOS_ASSERT(t.cFunctionCalled("pow_set_mining_settings"));
    delete module;
}

LOGOS_TEST(pow_set_mining_settings_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_set_mining_settings_error").returns(1);

    LOGOS_ASSERT_FALSE(module->pow_set_mining_settings("{}").success);
    delete module;
}

LOGOS_TEST(pow_set_auto_claim_settings_succeeds) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_set_auto_claim_settings_error").returns(0);

    LOGOS_ASSERT_TRUE(module->pow_set_auto_claim_settings("{}").success);
    LOGOS_ASSERT(t.cFunctionCalled("pow_set_auto_claim_settings"));
    delete module;
}

LOGOS_TEST(pow_set_auto_claim_settings_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    t.mockCFunction("pow_set_auto_claim_settings_error").returns(1);

    LOGOS_ASSERT_FALSE(module->pow_set_auto_claim_settings("{}").success);
    delete module;
}

// ============================================================================
// Stream events (trampolines drive logos_events; end of stream = JSON null)
// ============================================================================

// Captured by the mock subscribe calls (mock_logos_blockchain.cpp).
extern BlockCallback g_lastNewBlockCallback;
extern BlockCallback g_lastProcessedBlockCallback;
extern BlockCallback g_lastLibBlockCallback;
// Recorded by the event stubs (event_stubs.cpp).
extern std::string g_lastNewBlockEventJson;
extern std::string g_lastProcessedBlockEventJson;
extern std::string g_lastLibBlockEventJson;

LOGOS_TEST(processed_block_stream_forwards_json_and_null_sentinel) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);
    LOGOS_ASSERT_TRUE(g_lastProcessedBlockCallback != nullptr);

    g_lastProcessedBlockEventJson.clear();
    g_lastProcessedBlockCallback(R"({"header_id":"abc","transactions":[]})");
    LOGOS_ASSERT_EQ(g_lastProcessedBlockEventJson, std::string(R"({"header_id":"abc","transactions":[]})"));

    g_lastProcessedBlockCallback(nullptr);
    LOGOS_ASSERT_EQ(g_lastProcessedBlockEventJson, std::string("null"));
    delete module;
}

LOGOS_TEST(lib_block_stream_forwards_json_and_null_sentinel) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);
    LOGOS_ASSERT_TRUE(g_lastLibBlockCallback != nullptr);

    g_lastLibBlockEventJson.clear();
    g_lastLibBlockCallback(R"({"header_id":"def","slot":9})");
    LOGOS_ASSERT_EQ(g_lastLibBlockEventJson, std::string(R"({"header_id":"def","slot":9})"));

    g_lastLibBlockCallback(nullptr);
    LOGOS_ASSERT_EQ(g_lastLibBlockEventJson, std::string("null"));
    delete module;
}

LOGOS_TEST(new_block_stream_forwards_wrapped_json_and_null_sentinel) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);
    LOGOS_ASSERT_TRUE(g_lastNewBlockCallback != nullptr);

    g_lastNewBlockEventJson.clear();
    g_lastNewBlockCallback(R"({"slot":1})");
    LOGOS_ASSERT_EQ(g_lastNewBlockEventJson, std::string(R"({"block":"{\"slot\":1}"})"));

    g_lastNewBlockCallback(nullptr);
    LOGOS_ASSERT_EQ(g_lastNewBlockEventJson, std::string("null"));
    delete module;
}

// ============================================================================
// Stream subscription
// ============================================================================

LOGOS_TEST(subscribe_fails_when_node_not_running) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    LOGOS_ASSERT_FALSE(module.subscribe_to_new_blocks().success);
    LOGOS_ASSERT_FALSE(module.subscribe_to_processed_blocks().success);
    LOGOS_ASSERT_FALSE(module.subscribe_to_lib_blocks().success);
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("subscribe_to_new_blocks"));
}

LOGOS_TEST(subscribe_refuses_while_subscribed) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    StdLogosResult result = module->subscribe_to_new_blocks();
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "already subscribed"));
    LOGOS_ASSERT_FALSE(module->subscribe_to_processed_blocks().success);
    LOGOS_ASSERT_FALSE(module->subscribe_to_lib_blocks().success);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_new_blocks"), 1);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_processed_blocks"), 1);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_lib_blocks"), 1);
    delete module;
}

LOGOS_TEST(subscribe_after_stream_ended) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    g_lastNewBlockCallback(nullptr);
    g_lastProcessedBlockCallback(nullptr);
    g_lastLibBlockCallback(nullptr);

    LOGOS_ASSERT_TRUE(module->subscribe_to_new_blocks().success);
    LOGOS_ASSERT_TRUE(module->subscribe_to_processed_blocks().success);
    LOGOS_ASSERT_TRUE(module->subscribe_to_lib_blocks().success);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_new_blocks"), 2);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_processed_blocks"), 2);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_lib_blocks"), 2);

    // Subscribed again, so a second subscribe is refused.
    LOGOS_ASSERT_FALSE(module->subscribe_to_new_blocks().success);
    delete module;
}

LOGOS_TEST(subscribe_can_retry_after_failure) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    g_lastNewBlockCallback(nullptr);

    t.mockCFunction("subscribe_to_new_blocks").returns(1);
    StdLogosResult failed = module->subscribe_to_new_blocks();
    LOGOS_ASSERT_FALSE(failed.success);
    LOGOS_ASSERT_TRUE(contains(failed.error, "mock error"));

    t.mockCFunction("subscribe_to_new_blocks").returns(0);
    LOGOS_ASSERT_TRUE(module->subscribe_to_new_blocks().success);
    delete module;
}

LOGOS_TEST(restart_subscribes_streams_again) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);

    // stop() clears the active flags even though no NULL is delivered.
    LOGOS_ASSERT_TRUE(module->stop().success);
    LOGOS_ASSERT_TRUE(module->start(tmpDir.filePath("config.json"), "").success);
    LOGOS_ASSERT_EQ(t.cFunctionCallCount("subscribe_to_new_blocks"), 2);
    delete module;
}

// Stream events are not delivered after the module stops (s_instance cleared).
LOGOS_TEST(stream_events_not_delivered_after_stop) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* module = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(module != nullptr);
    LOGOS_ASSERT_TRUE(module->stop().success);

    g_lastProcessedBlockEventJson.clear();
    g_lastProcessedBlockCallback(R"({"header_id":"abc"})");
    LOGOS_ASSERT_EQ(g_lastProcessedBlockEventJson, std::string());
    delete module;
}

// The node's callbacks go to the module that started last: destroying another one doesn't cut it off.
LOGOS_TEST(stream_events_still_delivered_after_another_module_is_destroyed) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    auto* first = createStartedModule(t, tmpDir);
    auto* second = createStartedModule(t, tmpDir);
    LOGOS_ASSERT_TRUE(first != nullptr);
    LOGOS_ASSERT_TRUE(second != nullptr);
    delete first;

    g_lastProcessedBlockEventJson.clear();
    g_lastProcessedBlockCallback(R"({"header_id":"abc"})");
    LOGOS_ASSERT_EQ(g_lastProcessedBlockEventJson, std::string(R"({"header_id":"abc"})"));
    delete second;
}

// ============================================================================
// Config management (operate on file paths, no running node required)
// ============================================================================

LOGOS_TEST(participate_returns_0_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("participate").returns(0);

    LOGOS_ASSERT_TRUE(module.participate("/tmp/config.yaml", "/tmp/out", "1.2.3.4", 3000).success);
    LOGOS_ASSERT_EQ(g_lastParticipateExternalPort, std::string("3000"));
    LOGOS_ASSERT(t.cFunctionCalled("participate"));
}

LOGOS_TEST(participate_returns_1_on_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("participate").returns(1);

    LOGOS_ASSERT_FALSE(module.participate("/tmp/config.yaml", "/tmp/out", "", 0).success);
}

// ============================================================================
// Keystore (generate_key / add_key / remove_key)
// ============================================================================

LOGOS_TEST(generate_key_returns_id_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_key").returns("key-abc123");
    t.mockCFunction("generate_key_error").returns(0);

    StdLogosResult result = module.generate_key("/tmp/keystore.yaml", "ed25519", "");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("key-abc123"));
    LOGOS_ASSERT(t.cFunctionCalled("generate_key"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
}

LOGOS_TEST(generate_key_accepts_zk_type) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_key").returns("zk-key");
    t.mockCFunction("generate_key_error").returns(0);

    StdLogosResult result = module.generate_key("/tmp/keystore.yaml", "ZK", "my-title");
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("zk-key"));
}

LOGOS_TEST(generate_key_rejects_invalid_key_type) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    StdLogosResult result = module.generate_key("/tmp/keystore.yaml", "rsa", "");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "key_type"));
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("generate_key"));
}

LOGOS_TEST(generate_key_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("generate_key_error").returns(1);

    StdLogosResult result = module.generate_key("/tmp/keystore.yaml", "ed25519", "");
    LOGOS_ASSERT_FALSE(result.success);
}

LOGOS_TEST(add_key_returns_0_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("add_key").returns(0);

    LOGOS_ASSERT_TRUE(module.add_key("/tmp/keystore.yaml", "ed25519", VALID_HEX, "").success);
    LOGOS_ASSERT(t.cFunctionCalled("add_key"));
}

LOGOS_TEST(add_key_rejects_invalid_key_type) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    LOGOS_ASSERT_FALSE(module.add_key("/tmp/keystore.yaml", "bogus", VALID_HEX, "").success);
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("add_key"));
}

LOGOS_TEST(add_key_returns_1_on_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("add_key").returns(1);

    LOGOS_ASSERT_FALSE(module.add_key("/tmp/keystore.yaml", "zk", VALID_HEX, "title").success);
}

LOGOS_TEST(remove_key_returns_0_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("remove_key").returns(0);

    LOGOS_ASSERT_TRUE(module.remove_key("/tmp/keystore.yaml", "my-key").success);
    LOGOS_ASSERT(t.cFunctionCalled("remove_key"));
}

LOGOS_TEST(remove_key_returns_1_on_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("remove_key").returns(1);

    LOGOS_ASSERT_FALSE(module.remove_key("/tmp/keystore.yaml", "my-key").success);
}

// ============================================================================
// Identity (get_peer_id)
// ============================================================================

LOGOS_TEST(get_peer_id_returns_id_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("get_peer_id").returns("12D3KooWPeerId");
    t.mockCFunction("get_peer_id_error").returns(0);

    StdLogosResult result = module.get_peer_id("/tmp/config.yaml");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), std::string("12D3KooWPeerId"));
    LOGOS_ASSERT(t.cFunctionCalled("get_peer_id"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
}

LOGOS_TEST(get_peer_id_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("get_peer_id_error").returns(1);

    StdLogosResult result = module.get_peer_id("/tmp/config.yaml");
    LOGOS_ASSERT_FALSE(result.success);
}

// ============================================================================
// Effective config (show_config)
// ============================================================================

LOGOS_TEST(show_config_returns_yaml_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    const std::string yaml = "network:\n  backend:\n    swarm:\n      node_key: <secret>\n";
    t.mockCFunction("show_config").returns(yaml.c_str());
    t.mockCFunction("show_config_error").returns(0);

    StdLogosResult result = module.show_config("/tmp/config.yaml");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(result.value.get<std::string>(), yaml);
    LOGOS_ASSERT(t.cFunctionCalled("show_config"));
    LOGOS_ASSERT(t.cFunctionCalled("free_cstring"));
}

LOGOS_TEST(show_config_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("show_config_error").returns(1);

    StdLogosResult result = module.show_config("/tmp/config.yaml");
    LOGOS_ASSERT_FALSE(result.success);
}

// ============================================================================
// Deployment info (get_deployment_info)
// ============================================================================

LOGOS_TEST(get_deployment_info_returns_json_on_success) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("get_deployment_info_error").returns(0);
    t.mockCFunction("deployment_chain_id").returns("devnet");
    t.mockCFunction("deployment_genesis_time").returns(1700000);

    StdLogosResult result = module.get_deployment_info("/tmp/config.yaml", "");
    LOGOS_ASSERT_TRUE(result.success);
    std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"chain_id\":\"devnet\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"genesis_time\":1700000"));
    LOGOS_ASSERT_TRUE(contains(json, "\"protocol_names\""));
    LOGOS_ASSERT(t.cFunctionCalled("get_deployment_info"));
    LOGOS_ASSERT(t.cFunctionCalled("free_deployment_info"));
}

LOGOS_TEST(get_deployment_info_returns_error_on_ffi_failure) {
    auto t = LogosTestContext("blockchain_module");
    LogosBlockchainModule module;

    t.mockCFunction("get_deployment_info_error").returns(1);

    LOGOS_ASSERT_FALSE(module.get_deployment_info("/tmp/config.yaml", "").success);
    LOGOS_ASSERT_FALSE(t.cFunctionCalled("free_deployment_info"));
}

// ============================================================================
// PoW config (pow_configure)
// ============================================================================

// A generated user_config.yaml, cut down to the sections these methods read and
// write but keeping their exact shape: serde_yaml block style, two-space indent,
// `wallet` appearing both at the top level and under cryptarchia.leader, and a
// KMS section whose local tags a whole-document rewrite would be free to mangle.
static const char* const GENERATED_CONFIG = R"(cryptarchia:
  network:
    bootstrap:
      ibd:
        peers:
        - 12D3KooWFoo
  leader:
    wallet:
      max_tx_fee: 18446744073709551615
      funding_pk: 39e16b432574571a6bcd8ee36e370589641bd9f35367f6f97a972453c46c3225
sdp:
  wallet:
    funding_pk: 9750fa86471fddc69749aa9f8568ef6635e64d9f9aa815e8cb932cea183c8e18
kms:
  backend:
    keys:
      cce9796339efd968df9cd463bc2248e4b29c86409496e8b2599da8c4c1074d22: !Zk 23224f5a
wallet:
  known_keys:
    39e16b432574571a6bcd8ee36e370589641bd9f35367f6f97a972453c46c3225: 39e16b432574571a6bcd8ee36e370589641bd9f35367f6f97a972453c46c3225
    9750fa86471fddc69749aa9f8568ef6635e64d9f9aa815e8cb932cea183c8e18: 9750fa86471fddc69749aa9f8568ef6635e64d9f9aa815e8cb932cea183c8e18
  voucher_master_key_id: cce9796339efd968df9cd463bc2248e4b29c86409496e8b2599da8c4c1074d22
pow:
  mining:
    max_threads: null
    max_tickets_per_block: 4
  auto_claim:
    targets: []
    tick:
      unit: seconds
      value: 300
state:
  path: null
)";

static const std::string LEADER_FUNDING_PK =
    "39e16b432574571a6bcd8ee36e370589641bd9f35367f6f97a972453c46c3225";
static const std::string SDP_FUNDING_PK =
    "9750fa86471fddc69749aa9f8568ef6635e64d9f9aa815e8cb932cea183c8e18";

static std::string writeGeneratedConfig(const TempDir& dir) {
    const std::string path = dir.filePath("user_config.yaml");
    std::ofstream(path) << GENERATED_CONFIG;
    return path;
}

static std::string readFileText(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// The pow section as the file now holds it, in the shape pow_configure takes.
static nlohmann::json readPow(const std::string& config) {
    const StdLogosResult result = LogosBlockchainModule::read_pow_config(config);
    if (!result.success) return nlohmann::json();
    return nlohmann::json::parse(result.value.get<std::string>());
}

static nlohmann::json target(const std::string& public_key, const std::string& threshold) {
    return nlohmann::json{{"public_key", public_key}, {"threshold", threshold}};
}

// Empty target = the leader's funding key: PoS stakes from it, so paying mined
// rewards there is what turns mining into stake.
LOGOS_TEST(pow_configure_defaults_an_empty_key_to_the_leader_funding_key) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());
    const std::string config = writeGeneratedConfig(tmpDir);

    StdLogosResult result = LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 100000000}]})"
    );
    LOGOS_ASSERT_TRUE(result.success);

    // The empty key resolved to the leader's funding key, read out of the config.
    const nlohmann::json pow = readPow(config);
    LOGOS_ASSERT_EQ(pow["auto_claim_targets"], nlohmann::json::array({target(LEADER_FUNDING_PK, "100000000")}));
    // Nothing else is named, so the rest of pow is left as it was.
    LOGOS_ASSERT_TRUE(pow["max_threads"].is_null());
    LOGOS_ASSERT_EQ(pow["max_tickets_per_block"], nlohmann::json("4"));
    LOGOS_ASSERT_EQ(pow["tick_seconds"], nlohmann::json("300"));
}

// A 0x prefix and upper case are normalised, so the written target matches the
// form the node's own config uses.
LOGOS_TEST(pow_configure_normalises_an_explicit_target) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    const std::string upper = "0x" + []() {
        std::string s = SDP_FUNDING_PK;
        std::transform(s.begin(), s.end(), s.begin(), ::toupper);
        return s;
    }();

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": ")" + upper + R"(", "threshold": 1}]})"
    ).success);

    // Written in the form the node's own config uses: lower case, no 0x.
    LOGOS_ASSERT_EQ(readPow(config)["auto_claim_targets"], nlohmann::json::array({target(SDP_FUNDING_PK, "1")}));
    LOGOS_ASSERT_FALSE(contains(readFileText(config), "0x"));
}

// The node aborts startup on a target the wallet does not track, so catching it
// here turns a node that will not boot into an error the caller can act on.
LOGOS_TEST(pow_configure_rejects_an_untracked_target) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    const std::string before = readFileText(config);

    StdLogosResult result = LogosBlockchainModule::pow_configure(
        config,
        R"({"auto_claim_targets": [{"public_key": ")" + std::string(64, 'a') + R"(", "threshold": 100}]})"
    );
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "known_keys"));
    LOGOS_ASSERT_EQ(readFileText(config), before);
}

LOGOS_TEST(pow_configure_rejects_a_malformed_target) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    StdLogosResult result = LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "not-hex", "threshold": 100}]})"
    );
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "64 hex characters"));
}

// Re-running the write must replace the target list, not stack a second one on
// top of it.
LOGOS_TEST(pow_configure_replaces_an_existing_target) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 100000000}]})"
    ).success);
    const std::string once = readFileText(config);

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 100000000}]})"
    ).success);
    LOGOS_ASSERT_EQ(readFileText(config), once);

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": ")" + SDP_FUNDING_PK + R"(", "threshold": 5}]})"
    ).success);
    // A list is replaced whole, so the new target is the only one named.
    LOGOS_ASSERT_EQ(readPow(config)["auto_claim_targets"], nlohmann::json::array({target(SDP_FUNDING_PK, "5")}));
    LOGOS_ASSERT_FALSE(contains(readFileText(config), "- public_key: " + LEADER_FUNDING_PK));
}

// A config written before the node had a pow section still gets one, and the
// rewrite keeps everything else: the KMS section's local tags included.
LOGOS_TEST(pow_configure_adds_a_missing_pow_section) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = tmpDir.filePath("user_config.yaml");
    const std::string text = GENERATED_CONFIG;
    const size_t pow_at = text.find("pow:\n");
    const size_t state_at = text.find("state:\n");
    LOGOS_ASSERT_TRUE(pow_at != std::string::npos && state_at != std::string::npos);
    std::ofstream(config) << text.substr(0, pow_at) + text.substr(state_at);
    LOGOS_ASSERT_FALSE(contains(readFileText(config), "pow:"));

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 100000000}]})"
    ).success);

    const std::string after = readFileText(config);
    LOGOS_ASSERT_TRUE(contains(after, "pow:\n"));
    LOGOS_ASSERT_EQ(
        readPow(config)["auto_claim_targets"], nlohmann::json::array({target(LEADER_FUNDING_PK, "100000000")})
    );
    LOGOS_ASSERT_TRUE(contains(after, "!Zk 23224f5a"));
    LOGOS_ASSERT_TRUE(contains(after, "- 12D3KooWFoo"));
    LOGOS_ASSERT_TRUE(contains(after, "path: null"));
}

LOGOS_TEST(pow_configure_fails_on_a_missing_config) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;

    StdLogosResult result =
        LogosBlockchainModule::pow_configure(tmpDir.filePath("absent.yaml"), R"({"max_threads": 1})");
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Failed to open"));
}

// The config holds the node's network key, so the rewritten file is readable only by its owner.
LOGOS_TEST(pow_configure_leaves_the_config_readable_only_by_its_owner) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());
    const std::string config = writeGeneratedConfig(tmpDir);
    fs::permissions(
        config, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::others_read
    );

    StdLogosResult result = LogosBlockchainModule::pow_configure(config, R"({"max_tickets_per_block": 2})");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_TRUE(fs::status(config).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
    LOGOS_ASSERT_EQ(readPow(config)["max_tickets_per_block"], nlohmann::json("2"));
}

// What an interrupted write left at the temporary path, a link included, is replaced rather than written through.
LOGOS_TEST(pow_configure_does_not_write_through_a_link_at_its_temporary_path) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_TRUE(tmpDir.isValid());
    const std::string config = writeGeneratedConfig(tmpDir);
    const std::string target = tmpDir.filePath("target");
    std::ofstream(target) << "untouched";
    fs::create_symlink(target, config + ".tmp");

    StdLogosResult result = LogosBlockchainModule::pow_configure(config, R"({"max_tickets_per_block": 2})");
    LOGOS_ASSERT_TRUE(result.success);
    LOGOS_ASSERT_EQ(readFileText(target), std::string("untouched"));
    LOGOS_ASSERT_TRUE(fs::is_regular_file(fs::symlink_status(config)));
    LOGOS_ASSERT_FALSE(fs::exists(fs::symlink_status(config + ".tmp")));
    LOGOS_ASSERT_EQ(readPow(config)["max_tickets_per_block"], nlohmann::json("2"));
}

LOGOS_TEST(pow_configure_caps_the_search_pool) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(config, R"({"max_threads": 1})").success);
    LOGOS_ASSERT_EQ(readPow(config)["max_threads"], nlohmann::json("1"));
    LOGOS_ASSERT_FALSE(contains(readFileText(config), "max_threads: null"));

    // null is a real value: one thread per logical CPU.
    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(config, R"({"max_threads": null})").success);
    LOGOS_ASSERT_TRUE(readPow(config)["max_threads"].is_null());
    LOGOS_ASSERT_TRUE(contains(readFileText(config), "max_threads: null"));
}

// The node types these as NonZeroUsize: a 0 would only surface as a
// deserialization error at startup.
LOGOS_TEST(pow_configure_rejects_zero_valued_counts) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    const std::string before = readFileText(config);

    LOGOS_ASSERT_FALSE(LogosBlockchainModule::pow_configure(config, R"({"max_threads": 0})").success);
    LOGOS_ASSERT_FALSE(
        LogosBlockchainModule::pow_configure(config, R"({"max_tickets_per_block": 0})").success
    );
    LOGOS_ASSERT_FALSE(LogosBlockchainModule::pow_configure(config, R"({"tick_seconds": 0})").success);
    LOGOS_ASSERT_EQ(readFileText(config), before);
}

// The whole section in one write: the wizard's Confirm sends exactly this.
LOGOS_TEST(pow_configure_writes_every_setting_in_one_pass) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    const std::string payload = R"({
        "max_threads": 1,
        "max_tickets_per_block": 2,
        "tick_seconds": 120,
        "auto_claim_targets": [
            {"public_key": ")" + LEADER_FUNDING_PK + R"(", "threshold": 100},
            {"public_key": ")" + SDP_FUNDING_PK + R"(", "threshold": "18446744073709551615"}
        ]
    })";
    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(config, payload).success);

    const nlohmann::json expected{
        {"max_threads", "1"},
        {"max_tickets_per_block", "2"},
        {"tick_seconds", "120"},
        {"auto_claim_targets",
         nlohmann::json::array({target(LEADER_FUNDING_PK, "100"), target(SDP_FUNDING_PK, "18446744073709551615")})},
    };
    LOGOS_ASSERT_EQ(readPow(config), expected);

    // The pow section is written in the shape the node's own config uses, and
    // the sections around it survive the rewrite, tags included.
    const std::string after = readFileText(config);
    LOGOS_ASSERT_TRUE(contains(after, "    tick:\n      unit: seconds\n      value: 120\n"));
    LOGOS_ASSERT_TRUE(contains(after, "!Zk 23224f5a"));
    LOGOS_ASSERT_TRUE(contains(after, "- 12D3KooWFoo"));
}

// An absent field is not the same as a zero one: it leaves that part alone, so
// a caller can edit targets without restating the mining knobs.
LOGOS_TEST(pow_configure_leaves_omitted_fields_alone) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"max_threads": 4, "max_tickets_per_block": 2, "tick_seconds": 120})"
    ).success);
    // Targets were never mentioned, so the existing (empty) list is untouched.
    nlohmann::json pow = readPow(config);
    LOGOS_ASSERT_EQ(pow["auto_claim_targets"], nlohmann::json::array());
    LOGOS_ASSERT_EQ(pow["max_threads"], nlohmann::json("4"));

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 7}]})"
    ).success);
    // ...and a targets-only write names no mining key, so those survive too.
    pow = readPow(config);
    LOGOS_ASSERT_EQ(pow["max_threads"], nlohmann::json("4"));
    LOGOS_ASSERT_EQ(pow["max_tickets_per_block"], nlohmann::json("2"));
    LOGOS_ASSERT_EQ(pow["tick_seconds"], nlohmann::json("120"));
    LOGOS_ASSERT_EQ(pow["auto_claim_targets"], nlohmann::json::array({target(LEADER_FUNDING_PK, "7")}));
}

// An empty list is how auto-claim is turned off: the node arms it at startup
// only when the target list is non-empty.
LOGOS_TEST(pow_configure_clears_the_target_list) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 7}]})"
    ).success);
    LOGOS_ASSERT_TRUE(contains(readFileText(config), "public_key"));

    StdLogosResult result =
        LogosBlockchainModule::pow_configure(config, R"({"auto_claim_targets": []})");
    LOGOS_ASSERT_TRUE(result.success);

    // An empty list is how auto-claim is turned off, and a list is replaced
    // whole, so this clears whatever the config held.
    LOGOS_ASSERT_EQ(readPow(config)["auto_claim_targets"], nlohmann::json::array());
    LOGOS_ASSERT_TRUE(contains(readFileText(config), "targets: []"));
    LOGOS_ASSERT_FALSE(contains(readFileText(config), "public_key"));
}

// Every field is validated before the file is touched, so one bad target does
// not leave the accepted mining knobs applied to a half-written section.
LOGOS_TEST(pow_configure_rejects_a_bad_target_without_writing_the_good_fields) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    const std::string before = readFileText(config);

    const std::string payload = R"({
        "max_threads": 1,
        "auto_claim_targets": [
            {"public_key": ")" + LEADER_FUNDING_PK + R"(", "threshold": 100},
            {"public_key": ")" + std::string(64, 'a') + R"(", "threshold": 100}
        ]
    })";

    StdLogosResult result = LogosBlockchainModule::pow_configure(config, payload);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "known_keys"));
    LOGOS_ASSERT_EQ(readFileText(config), before);
}

// Two entries for one key would make which threshold applies ambiguous.
LOGOS_TEST(pow_configure_rejects_a_duplicate_key) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);

    const std::string payload = R"({"auto_claim_targets": [
        {"public_key": ")" + LEADER_FUNDING_PK + R"(", "threshold": 100},
        {"public_key": "0x)" + LEADER_FUNDING_PK + R"(", "threshold": 200}
    ]})";

    StdLogosResult result = LogosBlockchainModule::pow_configure(config, payload);
    LOGOS_ASSERT_FALSE(result.success);
    LOGOS_ASSERT_TRUE(contains(result.error, "Duplicate"));
}

LOGOS_TEST(pow_configure_rejects_malformed_json) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    const std::string before = readFileText(config);

    LOGOS_ASSERT_FALSE(LogosBlockchainModule::pow_configure(config, "{").success);
    LOGOS_ASSERT_FALSE(LogosBlockchainModule::pow_configure(config, "[]").success);
    LOGOS_ASSERT_FALSE(
        LogosBlockchainModule::pow_configure(config, R"({"auto_claim_targets": {}})").success
    );
    LOGOS_ASSERT_FALSE(
        LogosBlockchainModule::pow_configure(config, R"({"max_threads": "not-a-number"})").success
    );
    LOGOS_ASSERT_EQ(readFileText(config), before);
}

// A keystore as the node writes it: `public_keys` and `secret_keys` are
// separate mappings keyed by the same titles. `public_keys` maps a title to a
// key id, which is what wallet.known_keys is keyed by.
static const char* const KEYSTORE = R"(public_keys:
  Mining: 39e16b432574571a6bcd8ee36e370589641bd9f35367f6f97a972453c46c3225
  Savings: 9750fa86471fddc69749aa9f8568ef6635e64d9f9aa815e8cb932cea183c8e18
secret_keys:
  Mining: !Ed25519 1111111111111111111111111111111111111111111111111111111111111111
  Savings: !Zk 2222222222222222222222222222222222222222222222222222222222222222
)";

static const std::string MINING_SECRET(64, '1');
static const std::string SAVINGS_SECRET(64, '2');

static void writeKeystore(const TempDir& dir, const char* text) {
    std::ofstream(dir.filePath("keystore.yaml")) << text;
}

// One call for what the wizard needs from a config it has not started: the
// accounts it can offer, and the pow section as it stands.
LOGOS_TEST(read_accounts_reports_accounts_roles_and_titles) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    writeKeystore(tmpDir, KEYSTORE);

    StdLogosResult result = LogosBlockchainModule().read_accounts(config);
    LOGOS_ASSERT_TRUE(result.success);
    const std::string json = result.value.get<std::string>();

    // Roles come from the config's own fields; one key can hold several.
    LOGOS_ASSERT_TRUE(contains(json, "\"public_key\":\"" + LEADER_FUNDING_PK + "\""));
    LOGOS_ASSERT_TRUE(contains(json, "leader_funding"));
    LOGOS_ASSERT_TRUE(contains(json, "sdp_funding"));
    // The fixture's voucher_master_key_id is not in known_keys, so no account
    // carries that role — roles only attach to keys the wallet tracks.
    LOGOS_ASSERT_FALSE(contains(json, "voucher_master"));
    // Titles come from the keystore beside it, joined on the key id.
    LOGOS_ASSERT_TRUE(contains(json, "\"title\":\"Mining\""));
}

// Another app's module doesn't know where the running node's config is: an empty path reads
// the one it was started with, and only while it runs.
LOGOS_TEST(read_accounts_without_a_path_reads_the_running_nodes_config) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    writeKeystore(tmpDir, KEYSTORE);
    LogosBlockchainModule module;

    const StdLogosResult before = module.read_accounts("");
    LOGOS_ASSERT_FALSE(before.success);
    LOGOS_ASSERT_TRUE(contains(before.error, "No node is running"));

    t.mockCFunction("start_lb_node").returns(1);
    t.mockCFunction("subscribe_to_new_blocks").returns(0);
    LOGOS_ASSERT_TRUE(module.start(config, "").success);
    const StdLogosResult running = module.read_accounts("");
    LOGOS_ASSERT_TRUE(running.success);
    LOGOS_ASSERT_EQ(running.value.get<std::string>(), module.read_accounts(config).value.get<std::string>());
    LOGOS_ASSERT_TRUE(contains(running.value.get<std::string>(), "\"public_key\":\"" + LEADER_FUNDING_PK + "\""));

    LOGOS_ASSERT_TRUE(module.stop().success);
    LOGOS_ASSERT_FALSE(module.read_accounts("").success);
}

// The keystore is expected to become password-protected. Titles are decoration,
// so losing them must not fail the account list.
LOGOS_TEST(read_accounts_survives_an_unreadable_keystore) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    // No keystore written at all.

    StdLogosResult result = LogosBlockchainModule().read_accounts(config);
    LOGOS_ASSERT_TRUE(result.success);
    const std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, LEADER_FUNDING_PK));
    LOGOS_ASSERT_TRUE(contains(json, "\"title\":\"\""));
}

// Never reports anything from the keystore's secret half.
LOGOS_TEST(read_accounts_never_reports_secret_keys) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    writeKeystore(tmpDir, KEYSTORE);

    const std::string json =
        LogosBlockchainModule().read_accounts(config).value.get<std::string>();
    LOGOS_ASSERT_FALSE(contains(json, MINING_SECRET));
    LOGOS_ASSERT_FALSE(contains(json, SAVINGS_SECRET));
    LOGOS_ASSERT_FALSE(contains(json, "Ed25519"));
}

// Since node 0.3.3 a config holds only what differs from the defaults, and the
// keys live in the keystore alone. The reader puts the keystore's values
// underneath the file, so a sparse config lists its accounts like a full one
// and an auto-claim target still defaults to the leader's funding key.
static const char* const SPARSE_KEYSTORE = R"(public_keys:
  LeaderFunding: 39e16b432574571a6bcd8ee36e370589641bd9f35367f6f97a972453c46c3225
  NetworkSwarm: 9750fa86471fddc69749aa9f8568ef6635e64d9f9aa815e8cb932cea183c8e18
  VaucherMaster: 5a28a06daa1320faddef1be9429f550d7bebce09b96cc19a4943600b839b5619
secret_keys:
  LeaderFunding: !Zk 1111111111111111111111111111111111111111111111111111111111111111
  NetworkSwarm: !Ed25519 2222222222222222222222222222222222222222222222222222222222222222
  VaucherMaster: !Zk 3333333333333333333333333333333333333333333333333333333333333333
)";

LOGOS_TEST(read_accounts_fills_in_what_a_sparse_config_leaves_to_the_keystore) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = tmpDir.filePath("user_config.yaml");
    std::ofstream(config) << "network:\n  backend:\n    initial_peers: []\n";
    writeKeystore(tmpDir, SPARSE_KEYSTORE);

    const StdLogosResult result = LogosBlockchainModule().read_accounts(config);
    LOGOS_ASSERT_TRUE(result.success);
    const std::string json = result.value.get<std::string>();
    // The zk keys are the wallet's accounts; the swarm key is not one.
    LOGOS_ASSERT_TRUE(contains(json, "\"public_key\":\"39e16b43"));
    LOGOS_ASSERT_TRUE(contains(json, "\"public_key\":\"5a28a06d"));
    LOGOS_ASSERT_FALSE(contains(json, "\"public_key\":\"9750fa86"));
    LOGOS_ASSERT_TRUE(contains(json, "leader_funding"));
    LOGOS_ASSERT_TRUE(contains(json, "voucher_master"));
    LOGOS_ASSERT_TRUE(contains(json, "\"title\":\"LeaderFunding\""));

    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config, R"({"auto_claim_targets": [{"public_key": "", "threshold": 1}]})"
    ).success);
    const std::string written = readFileText(config);
    LOGOS_ASSERT_TRUE(contains(written, "public_key: 39e16b43"));
    // What the keystore provides is read, never written back.
    LOGOS_ASSERT_FALSE(contains(written, "known_keys"));
}

// The pow half mirrors pow_configure's input, so the wizard pre-fills from it.
// A generated config carries a target already, which is how the step knows
// auto-claim is on before the user touches anything.
LOGOS_TEST(read_pow_config_reports_the_current_section) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    const std::string config = writeGeneratedConfig(tmpDir);
    LOGOS_ASSERT_TRUE(LogosBlockchainModule::pow_configure(
        config,
        R"({"auto_claim_targets": [{"public_key": ")" + LEADER_FUNDING_PK + R"(", "threshold": "18446744073709551615"}]})"
    ).success);

    // The target just written comes back, alongside the generated mining knobs.
    StdLogosResult result = LogosBlockchainModule::read_pow_config(config);
    LOGOS_ASSERT_TRUE(result.success);
    const std::string json = result.value.get<std::string>();
    LOGOS_ASSERT_TRUE(contains(json, "\"max_tickets_per_block\":\"4\""));
    LOGOS_ASSERT_TRUE(contains(json, "\"tick_seconds\":\"300\""));
    // null stays null: it is the node's "one thread per logical CPU".
    LOGOS_ASSERT_TRUE(contains(json, "\"max_threads\":null"));
    // A u64 threshold survives as text, which is why thresholds travel as strings.
    LOGOS_ASSERT_EQ(
        readPow(config)["auto_claim_targets"],
        nlohmann::json::array({target(LEADER_FUNDING_PK, "18446744073709551615")})
    );
}

LOGOS_TEST(read_accounts_fails_on_a_missing_config) {
    auto t = LogosTestContext("blockchain_module");
    TempDir tmpDir;
    LOGOS_ASSERT_FALSE(
        LogosBlockchainModule().read_accounts(tmpDir.filePath("nope.yaml")).success
    );
}
