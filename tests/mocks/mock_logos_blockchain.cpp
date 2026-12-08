// Mock implementation of logos_blockchain C functions.
// Replaces the real Rust library at link time during unit tests.
// Return values are controlled via LogosCMockStore.

#include <logos_clib_mock.h>
#include <logos_blockchain.h>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

// Captures the paths passed to the most recent generate_user_config call so tests
// can assert the module's path routing. A null pointer is recorded as the
// sentinel "<null>".
std::string g_lastGeneratedOutput;
std::string g_lastGeneratedStatePath;
std::string g_lastGeneratedStoragePath;
std::string g_lastParticipateExternalPort;
std::string g_lastGeneratedLogsPath;
// When a test sets it, generate_user_config writes it to the output path, readable by every user as the node writes it.
std::string g_generatedConfigText;

// Captures the raw claim address passed to the most recent pow_claim call so
// tests can assert the module forwards it. A null pointer is recorded as the
// sentinel "<null>".
std::string g_lastPowClaimAddress;

// Same, for the tip passed to the most recent get_balance or
// get_claimable_vouchers call.
std::string g_lastOptionalTip;

// Captures the callbacks passed to the subscription calls so tests can drive
// the streams (including the NULL end-of-stream sentinel).
BlockCallback g_lastNewBlockCallback = nullptr;
BlockCallback g_lastProcessedBlockCallback = nullptr;
BlockCallback g_lastLibBlockCallback = nullptr;

static char s_fakeNode = 0;
static CryptarchiaInfo s_fakeCryptarchiaInfo = {};

// Known-address mock storage (up to 4 addresses)
static uint8_t s_mockAddr0[32];
static uint8_t s_mockAddr1[32];
static uint8_t s_mockAddr2[32];
static uint8_t s_mockAddr3[32];
static uint8_t* s_mockAddrs[] = { s_mockAddr0, s_mockAddr1, s_mockAddr2, s_mockAddr3 };
static ClaimableVoucher s_mockClaimableVouchers[4];

static OperationStatus make_status(int code) {
    OperationStatus s;
    s.code = static_cast<OperationStatusCode>(code);
    s.message = code != 0 ? strdup("mock error") : nullptr;
    return s;
}

static void record_optional_tip(const HeaderId* tip) {
    g_lastOptionalTip = tip ? std::string(reinterpret_cast<const char*>(tip), sizeof(HeaderId)) : "<null>";
}

extern "C" {

bool is_ok(const OperationStatus* status) {
    return status && status->code == OperationStatusCode_Ok;
}

OperationStatus generate_user_config(GenerateConfigArgs args) {
    LOGOS_CMOCK_RECORD("generate_user_config");
    g_lastGeneratedOutput = args.output ? args.output : "<null>";
    g_lastGeneratedStatePath = args.state_path ? args.state_path : "<null>";
    g_lastGeneratedStoragePath = args.storage_path ? args.storage_path : "<null>";
    g_lastGeneratedLogsPath = args.logs_path ? args.logs_path : "<null>";
    if (!g_generatedConfigText.empty() && args.output) {
        namespace fs = std::filesystem;
        std::ofstream(args.output) << g_generatedConfigText;
        fs::permissions(
            args.output, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::others_read
        );
    }
    return make_status(LOGOS_CMOCK_RETURN(int, "generate_user_config"));
}

NodeResult start_lb_node(const char* config_path, const char* deployment) {
    LOGOS_CMOCK_RECORD("start_lb_node");
    int ok = LOGOS_CMOCK_RETURN(int, "start_lb_node");
    NodeResult result;
    result.value = ok ? reinterpret_cast<LogosBlockchainNode*>(&s_fakeNode) : nullptr;
    result.error = make_status(ok ? 0 : 1);
    return result;
}

OperationStatus shutdown_node(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("shutdown_node");
    // Defaults to 0 (success) when a test sets no expectation. The real
    // function frees the node whether or not it reports success, so the failure
    // path is worth driving: the module has to drop its pointer either way.
    return make_status(LOGOS_CMOCK_RETURN(int, "shutdown_node"));
}

OperationStatus participate(
    const char* config_path,
    const char* output_dir,
    const char* external_address,
    const uint16_t* external_port)
{
    LOGOS_CMOCK_RECORD("participate");
    g_lastParticipateExternalPort = external_port ? std::to_string(*external_port) : "<null>";
    return make_status(LOGOS_CMOCK_RETURN(int, "participate"));
}

StringResult generate_key(
    const char* keystore_path,
    KeyType key_type,
    const char* key_title)
{
    LOGOS_CMOCK_RECORD("generate_key");
    StringResult result;
    const char* id = LOGOS_CMOCK_RETURN_STRING("generate_key");
    result.value = id ? strdup(id) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "generate_key_error"));
    return result;
}

OperationStatus add_key(
    const char* keystore_path,
    KeyType key_type,
    const char* key_hex,
    const char* key_title)
{
    LOGOS_CMOCK_RECORD("add_key");
    return make_status(LOGOS_CMOCK_RETURN(int, "add_key"));
}

OperationStatus remove_key(
    const char* keystore_path,
    const char* key_title)
{
    LOGOS_CMOCK_RECORD("remove_key");
    return make_status(LOGOS_CMOCK_RETURN(int, "remove_key"));
}

StringResult get_peer_id(const char* config_path) {
    LOGOS_CMOCK_RECORD("get_peer_id");
    StringResult result;
    const char* id = LOGOS_CMOCK_RETURN_STRING("get_peer_id");
    result.value = id ? strdup(id) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_peer_id_error"));
    return result;
}

StringResult show_config(const char* config_path) {
    LOGOS_CMOCK_RECORD("show_config");
    StringResult result;
    const char* yaml = LOGOS_CMOCK_RETURN_STRING("show_config");
    result.value = yaml ? strdup(yaml) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "show_config_error"));
    return result;
}

OperationStatus subscribe_to_new_blocks(LogosBlockchainNode* node, BlockCallback callback) {
    LOGOS_CMOCK_RECORD("subscribe_to_new_blocks");
    g_lastNewBlockCallback = callback;
    return make_status(LOGOS_CMOCK_RETURN(int, "subscribe_to_new_blocks"));
}

OperationStatus subscribe_to_processed_blocks(LogosBlockchainNode* node, BlockCallback callback) {
    LOGOS_CMOCK_RECORD("subscribe_to_processed_blocks");
    g_lastProcessedBlockCallback = callback;
    return make_status(LOGOS_CMOCK_RETURN(int, "subscribe_to_processed_blocks"));
}

OperationStatus subscribe_to_lib_blocks(LogosBlockchainNode* node, BlockCallback callback) {
    LOGOS_CMOCK_RECORD("subscribe_to_lib_blocks");
    g_lastLibBlockCallback = callback;
    return make_status(LOGOS_CMOCK_RETURN(int, "subscribe_to_lib_blocks"));
}

BalanceResult get_balance(LogosBlockchainNode* node, const uint8_t* address, const HeaderId* optional_tip) {
    LOGOS_CMOCK_RECORD("get_balance");
    record_optional_tip(optional_tip);
    BalanceResult result;
    result.value = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "get_balance_value"));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_balance_error"));
    return result;
}

TransferHashResult transfer_funds(LogosBlockchainNode* node, const TransferFundsArguments* args) {
    LOGOS_CMOCK_RECORD("transfer_funds");
    TransferHashResult result;
    memset(result.value, 0xAB, sizeof(Hash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "transfer_funds_error"));
    return result;
}

FfiLeaderClaimResult leader_claim(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("leader_claim");
    FfiLeaderClaimResult result;
    memset(result.value, 0xEF, sizeof(TxHash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "leader_claim_error"));
    return result;
}

KnownAddressesResult get_known_addresses(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_known_addresses");
    KnownAddressesResult result;
    int err = LOGOS_CMOCK_RETURN(int, "get_known_addresses_error");
    result.error = make_status(err);
    if (err == 0) {
        int count = LOGOS_CMOCK_RETURN(int, "get_known_addresses_count");
        if (count > 4) count = 4;
        memset(s_mockAddr0, 0x11, 32);
        memset(s_mockAddr1, 0x22, 32);
        memset(s_mockAddr2, 0x33, 32);
        memset(s_mockAddr3, 0x44, 32);
        result.value.addresses = s_mockAddrs;
        result.value.len = static_cast<size_t>(count);
    } else {
        result.value.addresses = nullptr;
        result.value.len = 0;
    }
    return result;
}

OperationStatus free_known_addresses(KnownAddresses addrs) {
    LOGOS_CMOCK_RECORD("free_known_addresses");
    return make_status(0);
}

FfiClaimableVouchersResult get_claimable_vouchers(LogosBlockchainNode* node, const HeaderId* optional_tip) {
    LOGOS_CMOCK_RECORD("get_claimable_vouchers");
    record_optional_tip(optional_tip);
    FfiClaimableVouchersResult result;
    int err = LOGOS_CMOCK_RETURN(int, "get_claimable_vouchers_error");
    result.error = make_status(err);
    if (err == 0) {
        int count = LOGOS_CMOCK_RETURN(int, "get_claimable_vouchers_count");
        if (count > 4) count = 4;
        memset(result.value.tip, 0xAA, sizeof(HeaderId));
        for (int i = 0; i < count; ++i) {
            memset(s_mockClaimableVouchers[i].commitment, 0x10 + i, sizeof(Hash));
            memset(s_mockClaimableVouchers[i].nullifier, 0x20 + i, sizeof(Hash));
        }
        result.value.vouchers = s_mockClaimableVouchers;
        result.value.len = static_cast<size_t>(count);
        result.value.reward_amount = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "claimable_vouchers_reward_amount"));
        result.value.total_claimable = result.value.reward_amount * static_cast<uint64_t>(count);
    } else {
        memset(result.value.tip, 0, sizeof(HeaderId));
        result.value.vouchers = nullptr;
        result.value.len = 0;
        result.value.reward_amount = 0;
        result.value.total_claimable = 0;
    }
    return result;
}

OperationStatus free_claimable_vouchers(ClaimableVouchers vouchers) {
    LOGOS_CMOCK_RECORD("free_claimable_vouchers");
    return make_status(0);
}

StringResult get_channel_state(LogosBlockchainNode* node, const uint8_t* channel_id) {
    LOGOS_CMOCK_RECORD("get_channel_state");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("get_channel_state");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_channel_state_error"));
    return result;
}

// Wallet-notes mock storage (up to 4 notes)
static WalletNote s_mockNotes[4];

FfiWalletNotesResult get_wallet_notes(
    LogosBlockchainNode* node,
    const uint8_t* wallet_address,
    const HeaderId* optional_tip)
{
    LOGOS_CMOCK_RECORD("get_wallet_notes");
    FfiWalletNotesResult result;
    memset(&result.value, 0, sizeof(WalletNotes));
    int err = LOGOS_CMOCK_RETURN(int, "get_wallet_notes_error");
    result.error = make_status(err);
    if (err == 0) {
        int count = LOGOS_CMOCK_RETURN(int, "get_wallet_notes_count");
        if (count > 4) count = 4;
        if (count < 0) count = 0;
        for (int i = 0; i < count; ++i) {
            memset(s_mockNotes[i].id, 0x10 + i, sizeof(NoteId));
            s_mockNotes[i].value = static_cast<uint64_t>(100 * (i + 1));
        }
        memset(result.value.tip, 0xFF, sizeof(HeaderId));
        result.value.notes = count > 0 ? s_mockNotes : nullptr;
        result.value.len = static_cast<size_t>(count);
    }
    return result;
}

OperationStatus free_wallet_notes(WalletNotes notes) {
    LOGOS_CMOCK_RECORD("free_wallet_notes");
    return make_status(0);
}

// Leader-aged-notes mock storage (up to 4 notes)
static LeaderAgedNote s_mockLeaderAgedNotes[4];

FfiLeaderAgedNotesResult get_leader_aged_notes(
    const LogosBlockchainNode* node,
    const HeaderId* optional_tip)
{
    LOGOS_CMOCK_RECORD("get_leader_aged_notes");
    FfiLeaderAgedNotesResult result;
    memset(&result.value, 0, sizeof(LeaderAgedNotes));
    int err = LOGOS_CMOCK_RETURN(int, "get_leader_aged_notes_error");
    result.error = make_status(err);
    if (err == 0) {
        int count = LOGOS_CMOCK_RETURN(int, "get_leader_aged_notes_count");
        if (count > 4) count = 4;
        if (count < 0) count = 0;
        for (int i = 0; i < count; ++i) {
            memset(s_mockLeaderAgedNotes[i].id, 0x10 + i, sizeof(NoteId));
            s_mockLeaderAgedNotes[i].value = static_cast<uint64_t>(100 * (i + 1));
            memset(s_mockLeaderAgedNotes[i].public_key, 0xAA + 0x11 * i, 32);
            result.value.total_value += s_mockLeaderAgedNotes[i].value;
        }
        memset(result.value.tip, 0xFF, sizeof(HeaderId));
        result.value.notes = count > 0 ? s_mockLeaderAgedNotes : nullptr;
        result.value.len = static_cast<size_t>(count);
    }
    return result;
}

OperationStatus free_leader_aged_notes(LeaderAgedNotes notes) {
    LOGOS_CMOCK_RECORD("free_leader_aged_notes");
    return make_status(0);
}

StringResult wallet_fund_tx(LogosBlockchainNode* node, const char* request_json) {
    LOGOS_CMOCK_RECORD("wallet_fund_tx");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("wallet_fund_tx");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "wallet_fund_tx_error"));
    return result;
}

SubmitTransactionResult submit_signed_transaction(LogosBlockchainNode* node, const char* signed_tx_json) {
    LOGOS_CMOCK_RECORD("submit_signed_transaction");
    SubmitTransactionResult result;
    memset(result.value, 0xFA, sizeof(Hash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "submit_signed_transaction_error"));
    return result;
}

FfiChannelDepositResult channel_deposit(LogosBlockchainNode* node, const ChannelDepositArguments* arguments) {
    LOGOS_CMOCK_RECORD("channel_deposit");
    FfiChannelDepositResult result;
    memset(result.value, 0xBC, sizeof(Hash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "channel_deposit_error"));
    return result;
}

FfiChannelDepositResult channel_deposit_with_notes(
    LogosBlockchainNode* node,
    const ChannelDepositWithNotesArguments* arguments)
{
    LOGOS_CMOCK_RECORD("channel_deposit_with_notes");
    FfiChannelDepositResult result;
    memset(result.value, 0xDE, sizeof(Hash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "channel_deposit_with_notes_error"));
    return result;
}

BlendHashResult blend_join_as_core_node(
    LogosBlockchainNode* node,
    const char* locator,
    const uint8_t* locked_note_id)
{
    LOGOS_CMOCK_RECORD(locked_note_id ? "blend_join_as_core_node" : "blend_join_as_core_node_without_note");
    BlendHashResult result;
    memset(result.value, 0xCD, sizeof(Hash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "blend_join_as_core_node_error"));
    return result;
}

StringResult blend_info(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("blend_info");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("blend_info");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "blend_info_error"));
    return result;
}

FfiBlendRequirementsResult blend_requirements(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("blend_requirements");
    FfiBlendRequirementsResult result;
    int err = LOGOS_CMOCK_RETURN(int, "blend_requirements_error");
    result.error = make_status(err);
    result.value = BlendRequirements{};
    if (err == 0) {
        result.value.minimum_stake = 1000000000;
        result.value.declaration_activation_delay_epochs = 2;
        result.value.withdrawal_unlock_delay_epochs = 3;
        result.value.inactivity_timeout_epochs = 2;
        result.value.minimum_network_size_for_rewards = 32;
    }
    return result;
}

FfiStatusResult_BlendWithdrawal blend_withdraw(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("blend_withdraw");
    FfiStatusResult_BlendWithdrawal result;
    int err = LOGOS_CMOCK_RETURN(int, "blend_withdraw_error");
    result.error = make_status(err);
    result.value = BlendWithdrawal{};
    if (err == 0) {
        memset(result.value.tx_hash, 0xBB, sizeof(result.value.tx_hash));
        result.value.unlocks_at_epoch = static_cast<uint32_t>(LOGOS_CMOCK_RETURN(int, "blend_withdraw_unlocks_at_epoch"));
    }
    return result;
}

FfiBlendRewardsResult blend_rewards(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("blend_rewards");
    FfiBlendRewardsResult result;
    int err = LOGOS_CMOCK_RETURN(int, "blend_rewards_error");
    result.error = make_status(err);
    result.value = BlendRewards{};
    if (err == 0) {
        memset(result.value.zk_id, 0xCC, sizeof(result.value.zk_id));
        // A non-zero flag sets the estimate for activity epoch 4: a premium share of 600 out of 1500.
        if (LOGOS_CMOCK_RETURN(int, "blend_rewards_has_estimate") != 0) {
            result.value.estimate.is_some = true;
            result.value.estimate.value.activity_epoch = 4;
            result.value.estimate.value.pool = 1500;
            result.value.estimate.value.network = {5, 4};
            result.value.estimate.value.in_activity_epoch = true;
            result.value.estimate.value.did_submit_proof = true;
            result.value.estimate.value.is_premium = true;
            result.value.estimate.value.estimated_reward = 600;
        }
    }
    return result;
}

static char s_fakeLocator[] = "/ip4/1.2.3.4/udp/3000/quic-v1";
static char* s_fakeLocators[] = {s_fakeLocator};

FfiBlendStatusResult blend_status(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("blend_status");
    FfiBlendStatusResult result;
    int err = LOGOS_CMOCK_RETURN(int, "blend_status_error");
    result.error = make_status(err);
    result.value = BlendStatus{};
    if (err == 0) {
        SdpBlendStatus& sdp = result.value.sdp;
        sdp.current_epoch = 9;
        sdp.declaration_state = static_cast<DeclarationState>(LOGOS_CMOCK_RETURN(int, "blend_status_declaration_state"));
        // A non-zero flag makes the node an active core node, declared in epoch 5 and failing its proof for epoch 8.
        if (LOGOS_CMOCK_RETURN(int, "blend_status_is_core") != 0) {
            DeclarationStatus& declaration_status = sdp.declaration.value;
            sdp.declaration.is_some = true;
            memset(declaration_status.id._0, 0xD0, sizeof(declaration_status.id._0));
            declaration_status.first_epoch_in_snapshot = 7;
            Declaration& declaration = declaration_status.declaration;
            memset(declaration.provider_id, 0xD1, sizeof(declaration.provider_id));
            memset(declaration.locked_note_id, 0xD3, sizeof(declaration.locked_note_id));
            declaration.locators = {s_fakeLocators, 1};
            memset(declaration.zk_id, 0xD2, sizeof(declaration.zk_id));
            declaration.created_epoch = 5;
            ActivityStatus& activity = sdp.activity.value;
            sdp.activity.is_some = true;
            activity.activity_epoch = {true, 8};
            activity.proof_state = {ProofStateKind_Failed, {true, MempoolRejected}};
            activity.last_active_epoch = 7;
            activity.last_fee = {true, 25};
            result.value.core = {true, {{4, 3}, 12}};
        }
    }
    return result;
}

OperationStatus free_blend_status(BlendStatus status) {
    LOGOS_CMOCK_RECORD("free_blend_status");
    return make_status(0);
}

FfiGetChainIdResult get_chain_id(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_chain_id");
    FfiGetChainIdResult result;
    const char* chain_id = LOGOS_CMOCK_RETURN_STRING("get_chain_id");
    result.value = chain_id ? strdup(chain_id) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_chain_id_error"));
    return result;
}

FfiGetForkDigestResult get_fork_digest(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_fork_digest");
    FfiGetForkDigestResult result;
    const char* fork_digest = LOGOS_CMOCK_RETURN_STRING("get_fork_digest");
    result.value = fork_digest ? strdup(fork_digest) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_fork_digest_error"));
    return result;
}

FfiGetOpenMetricsResult get_open_metrics(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_open_metrics");
    FfiGetOpenMetricsResult result;
    const char* text = LOGOS_CMOCK_RETURN_STRING("get_open_metrics");
    result.value = text ? strdup(text) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_open_metrics_error"));
    return result;
}

FfiGetBuildVersionInfoResult get_build_version_info(void) {
    LOGOS_CMOCK_RECORD("get_build_version_info");
    FfiGetBuildVersionInfoResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("get_build_version_info");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_build_version_info_error"));
    return result;
}

FfiNetworkInfoResult get_network_info(const LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_network_info");
    FfiNetworkInfoResult result;
    result.value.n_peers = static_cast<size_t>(LOGOS_CMOCK_RETURN(int, "network_n_peers"));
    result.value.n_connections = static_cast<uint32_t>(LOGOS_CMOCK_RETURN(int, "network_n_connections"));
    result.value.n_pending_connections = static_cast<uint32_t>(LOGOS_CMOCK_RETURN(int, "network_n_pending_connections"));
    result.value.n_discovered_peers = static_cast<size_t>(LOGOS_CMOCK_RETURN(int, "network_n_discovered_peers"));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_network_info_error"));
    return result;
}

StringResult get_block(LogosBlockchainNode* node, const HeaderId* header_id) {
    LOGOS_CMOCK_RECORD("get_block");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("get_block");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_block_error"));
    return result;
}

StringResult get_blocks(LogosBlockchainNode* node, uint64_t from_slot, uint64_t to_slot) {
    LOGOS_CMOCK_RECORD("get_blocks");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("get_blocks");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_blocks_error"));
    return result;
}

StringResult get_transaction(LogosBlockchainNode* node, const TxHash* tx_hash) {
    LOGOS_CMOCK_RECORD("get_transaction");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("get_transaction");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_transaction_error"));
    return result;
}

CryptarchiaInfoResult get_cryptarchia_info(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_cryptarchia_info");
    CryptarchiaInfoResult result;
    memset(&s_fakeCryptarchiaInfo, 0, sizeof(s_fakeCryptarchiaInfo));
    s_fakeCryptarchiaInfo.lib_slot = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "cryptarchia_lib_slot"));
    s_fakeCryptarchiaInfo.slot = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "cryptarchia_slot"));
    s_fakeCryptarchiaInfo.height = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "cryptarchia_height"));
    s_fakeCryptarchiaInfo.mode = static_cast<State>(LOGOS_CMOCK_RETURN(int, "cryptarchia_mode"));
    memset(s_fakeCryptarchiaInfo.lib, 0xEE, 32);
    memset(s_fakeCryptarchiaInfo.tip, 0xFF, 32);
    result.value = &s_fakeCryptarchiaInfo;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_cryptarchia_info_error"));
    return result;
}

OperationStatus free_cryptarchia_info(CryptarchiaInfo* info) {
    LOGOS_CMOCK_RECORD("free_cryptarchia_info");
    return make_status(0);
}

StringResult get_block_events(LogosBlockchainNode* node, const HeaderId* header_id) {
    LOGOS_CMOCK_RECORD("get_block_events");
    StringResult result;
    const char* json = LOGOS_CMOCK_RETURN_STRING("get_block_events");
    result.value = json ? strdup(json) : nullptr;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_block_events_error"));
    return result;
}

static char s_fakeString[] = "";
static DeploymentInfo s_fakeDeploymentInfo = {
    s_fakeString, 0, s_fakeString,
    {s_fakeString, s_fakeString, s_fakeString, s_fakeString, s_fakeString, s_fakeString},
};

FfiDeploymentInfoResult get_deployment_info(const char* config_path, const char* custom_deployment_path) {
    LOGOS_CMOCK_RECORD("get_deployment_info");
    FfiDeploymentInfoResult result;
    const char* chain_id = LOGOS_CMOCK_RETURN_STRING("deployment_chain_id");
    s_fakeDeploymentInfo.chain_id = chain_id ? const_cast<char*>(chain_id) : s_fakeString;
    s_fakeDeploymentInfo.genesis_time = static_cast<uint32_t>(LOGOS_CMOCK_RETURN(int, "deployment_genesis_time"));
    result.value = &s_fakeDeploymentInfo;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_deployment_info_error"));
    return result;
}

OperationStatus free_deployment_info(DeploymentInfo* info) {
    LOGOS_CMOCK_RECORD("free_deployment_info");
    return make_status(0);
}

static EraTiming s_fakeEraTiming = {};
static TimeInfo s_fakeTimeInfo = {};

TimeInfoResult get_time_info(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("get_time_info");
    TimeInfoResult result;
    s_fakeEraTiming.slot_duration_ms = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "time_slot_duration_ms"));
    s_fakeEraTiming.slots_per_epoch = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "time_slots_per_epoch"));
    s_fakeTimeInfo.era_timings = &s_fakeEraTiming;
    s_fakeTimeInfo.era_timings_len = 1;
    s_fakeTimeInfo.genesis_time_unix = static_cast<int64_t>(LOGOS_CMOCK_RETURN(int, "time_genesis_time_unix"));
    s_fakeTimeInfo.current_slot = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "time_current_slot"));
    s_fakeTimeInfo.current_epoch = static_cast<uint32_t>(LOGOS_CMOCK_RETURN(int, "time_current_epoch"));
    result.value = &s_fakeTimeInfo;
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "get_time_info_error"));
    return result;
}

OperationStatus free_time_info(TimeInfo* info) {
    LOGOS_CMOCK_RECORD("free_time_info");
    return make_status(0);
}

OperationStatus pow_start_mining(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("pow_start_mining");
    return make_status(LOGOS_CMOCK_RETURN(int, "pow_start_mining_error"));
}

OperationStatus pow_stop_mining(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("pow_stop_mining");
    return make_status(LOGOS_CMOCK_RETURN(int, "pow_stop_mining_error"));
}

OperationStatus pow_start_auto_claim(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("pow_start_auto_claim");
    return make_status(LOGOS_CMOCK_RETURN(int, "pow_start_auto_claim_error"));
}

OperationStatus pow_stop_auto_claim(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("pow_stop_auto_claim");
    return make_status(LOGOS_CMOCK_RETURN(int, "pow_stop_auto_claim_error"));
}

OperationStatus pow_set_mining_settings(const LogosBlockchainNode* node, const char* settings_json) {
    LOGOS_CMOCK_RECORD("pow_set_mining_settings");
    return make_status(LOGOS_CMOCK_RETURN(int, "pow_set_mining_settings_error"));
}

OperationStatus pow_set_auto_claim_settings(const LogosBlockchainNode* node, const char* settings_json) {
    LOGOS_CMOCK_RECORD("pow_set_auto_claim_settings");
    return make_status(LOGOS_CMOCK_RETURN(int, "pow_set_auto_claim_settings_error"));
}

FfiPoWClaimResult pow_claim(LogosBlockchainNode* node, const uint8_t* claim_address) {
    LOGOS_CMOCK_RECORD("pow_claim");
    if (claim_address) {
        g_lastPowClaimAddress.assign(claim_address, claim_address + sizeof(Hash));
    } else {
        g_lastPowClaimAddress = "<null>";
    }
    FfiPoWClaimResult result;
    memset(result.value, 0xCD, sizeof(Hash));
    result.error = make_status(LOGOS_CMOCK_RETURN(int, "pow_claim_error"));
    return result;
}

// PoW claimable-rewards mock storage (up to 4 tickets)
static uint64_t s_mockSlotsUntilExpiry[4];

FfiPoWClaimableRewardsResult pow_claimable_rewards(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("pow_claimable_rewards");
    FfiPoWClaimableRewardsResult result;
    int err = LOGOS_CMOCK_RETURN(int, "pow_claimable_rewards_error");
    result.error = make_status(err);
    if (err == 0) {
        int count = LOGOS_CMOCK_RETURN(int, "pow_claimable_rewards_count");
        if (count > 4) count = 4;
        for (int i = 0; i < count; ++i) {
            s_mockSlotsUntilExpiry[i] = static_cast<uint64_t>(100 + i);
        }
        result.value.claimable_tickets = static_cast<size_t>(count);
        result.value.slots_until_expiry = s_mockSlotsUntilExpiry;
        result.value.len = static_cast<size_t>(count);
    } else {
        result.value.claimable_tickets = 0;
        result.value.slots_until_expiry = nullptr;
        result.value.len = 0;
    }
    return result;
}

OperationStatus free_pow_claimable_rewards(PoWClaimableRewards rewards) {
    LOGOS_CMOCK_RECORD("free_pow_claimable_rewards");
    return make_status(0);
}

// PoW status mock storage (up to 4 auto-claim targets)
static PoWClaimTargetStatus s_mockClaimTargets[4];

FfiPoWStatusResult pow_status(LogosBlockchainNode* node) {
    LOGOS_CMOCK_RECORD("pow_status");
    FfiPoWStatusResult result;
    int err = LOGOS_CMOCK_RETURN(int, "pow_status_error");
    result.error = make_status(err);
    result.value = PoWStatus{};
    if (err == 0) {
        result.value.is_mining = LOGOS_CMOCK_RETURN(int, "pow_status_is_mining") != 0;
        result.value.are_rewards_enabled = LOGOS_CMOCK_RETURN(int, "pow_status_are_rewards_enabled") != 0;
        result.value.auto_claim.is_armed = LOGOS_CMOCK_RETURN(int, "pow_status_is_auto_claim_armed") != 0;
        result.value.auto_claim.tick = static_cast<uint64_t>(LOGOS_CMOCK_RETURN(int, "pow_status_tick"));
        // Non-zero selects slots, so the default (0) keeps the seconds unit.
        result.value.auto_claim.tick_unit =
            LOGOS_CMOCK_RETURN(int, "pow_status_tick_in_slots") != 0 ? Slots : Seconds;

        int count = LOGOS_CMOCK_RETURN(int, "pow_status_targets_count");
        if (count > 4) count = 4;
        if (count < 0) count = 0;
        for (int i = 0; i < count; ++i) {
            // Target i is keyed by 0xA0 + i, wants 1000 + i, and holds 10 + i.
            memset(s_mockClaimTargets[i].public_key, 0xA0 + i, sizeof(s_mockClaimTargets[i].public_key));
            s_mockClaimTargets[i].threshold = static_cast<uint64_t>(1000 + i);
            // A non-zero flag drops every balance, mimicking an unreadable wallet.
            bool unreadable = LOGOS_CMOCK_RETURN(int, "pow_status_balance_unreadable") != 0;
            s_mockClaimTargets[i].balance.is_some = !unreadable;
            s_mockClaimTargets[i].balance.value = unreadable ? 0 : static_cast<uint64_t>(10 + i);
        }
        result.value.auto_claim.targets = count > 0 ? s_mockClaimTargets : nullptr;
        result.value.auto_claim.targets_len = static_cast<size_t>(count);
    }
    return result;
}

OperationStatus free_pow_status(PoWStatus status) {
    LOGOS_CMOCK_RECORD("free_pow_status");
    return make_status(0);
}

OperationStatus free_cstring(char* s) {
    LOGOS_CMOCK_RECORD("free_cstring");
    free(s);
    return make_status(0);
}

void free_operation_status(OperationStatus status) {
    LOGOS_CMOCK_RECORD("free_operation_status");
    free(status.message);
}

} // extern "C"
