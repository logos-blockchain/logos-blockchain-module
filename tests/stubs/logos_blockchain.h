// Stub header for logos_blockchain — provides the same declarations as the real
// Rust-generated header so that logos_blockchain_module sources compile in tests.

#ifndef LOGOS_BLOCKCHAIN_H
#define LOGOS_BLOCKCHAIN_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// 32-byte hash/address types
typedef uint8_t Hash[32];
typedef uint8_t HeaderId[32];
typedef uint8_t TxHash[32];
typedef Hash NoteId;

// Opaque node handle
typedef struct LogosBlockchainNode LogosBlockchainNode;

// Operation status code (0 = OK)
typedef enum OperationStatusCode {
    OperationStatusCode_Ok = 0,
    OperationStatusCode_NotFound = 1,
    OperationStatusCode_NullPointer = 2,
    OperationStatusCode_RelayError = 3,
    OperationStatusCode_ChannelSendError = 4,
    OperationStatusCode_ChannelReceiveError = 5,
    OperationStatusCode_ServiceError = 6,
    OperationStatusCode_RuntimeError = 7,
    OperationStatusCode_DynError = 8,
    OperationStatusCode_InitializationError = 9,
    OperationStatusCode_StopError = 10,
    OperationStatusCode_ConfigurationError = 11,
    OperationStatusCode_ValidationError = 12,
    OperationStatusCode_NodeStopped = 13,
} OperationStatusCode;

// Operation status: code + Rust-allocated error message (free with free_operation_status).
typedef struct {
    OperationStatusCode code;
    char* message;
} OperationStatus;

// Consensus state enum
typedef enum { Bootstrapping, Online, NotStarted } State;

// Key type for generate_key / add_key
typedef enum { Ed25519, Zk } KeyType;

// Arguments for generate_user_config
typedef struct {
    const char** initial_peers;
    const uint32_t* initial_peers_count;
    const char* output;
    const uint16_t* net_port;
    const uint16_t* blend_port;
    const char* http_addr;
    const char* external_address;
    const char* state_path;
    const char* storage_path;
    const char* logs_path;
    const bool* skip_ibd;
    const char* log_filter;
    const char* kms_file;
} GenerateConfigArgs;

// Arguments for transfer_funds
typedef struct {
    const HeaderId* optional_tip;
    const uint8_t* change_public_key;
    const uint8_t* const* funding_public_keys;
    size_t funding_public_keys_len;
    const uint8_t* recipient_public_key;
    uint64_t amount;
} TransferFundsArguments;

// Arguments for channel_deposit (amount-based)
typedef struct {
    const HeaderId* optional_tip;
    const uint8_t* channel_id;
    const uint8_t* funding_public_key;
    uint64_t amount;
    const uint8_t* metadata;
    size_t metadata_len;
} ChannelDepositArguments;

// Arguments for channel_deposit_with_notes (note-based)
typedef struct {
    const HeaderId* optional_tip;
    const uint8_t* channel_id;
    const NoteId* input_note_ids;
    size_t input_note_ids_len;
    const uint8_t* metadata;
    size_t metadata_len;
    const uint8_t* change_public_key;
    const uint8_t* const* funding_public_keys;
    size_t funding_public_keys_len;
    uint64_t max_tx_fee;
} ChannelDepositWithNotesArguments;

// Known addresses result container
typedef struct {
    uint8_t** addresses;
    size_t len;
} KnownAddresses;

typedef struct {
    Hash commitment;
    Hash nullifier;
} ClaimableVoucher;

typedef struct {
    HeaderId tip;
    ClaimableVoucher* vouchers;
    size_t len;
    uint64_t reward_amount;
    uint64_t total_claimable;
} ClaimableVouchers;

// A single spendable wallet note (UTXO): its note ID and value.
typedef struct {
    NoteId id;
    uint64_t value;
} WalletNote;

// The set of spendable notes for a wallet address at a given tip.
typedef struct {
    HeaderId tip;
    WalletNote* notes;
    size_t len;
} WalletNotes;

// A wallet note old enough to take part in the leadership lottery.
typedef struct {
    NoteId id;
    uint64_t value;
    uint8_t public_key[32];
} LeaderAgedNote;

// The wallet's notes eligible to lead at a given tip.
typedef struct {
    HeaderId tip;
    LeaderAgedNote* notes;
    size_t len;
    uint64_t total_value;
} LeaderAgedNotes;

// Cryptarchia consensus info
typedef struct {
    uint8_t lib[32];
    uint64_t lib_slot;
    uint8_t tip[32];
    uint64_t slot;
    uint64_t height;
    State mode;
} CryptarchiaInfo;

// Time service info
typedef struct {
    size_t claimable_tickets;
    uint64_t* slots_until_expiry;
    size_t len;
} PoWClaimableRewards;

// How often the auto-claim ticker fires.
typedef enum { Seconds, Slots } PoWAutoClaimTickUnit;

// Optional u64 (cbindgen monomorphizes FfiOption<Value>).
typedef struct {
    bool is_some;
    uint64_t value;
} FfiOption_Value;

// One auto-claim target: the key paid, the balance it should reach, and the
// balance it currently holds (absent when the wallet couldn't be read).
typedef struct {
    uint8_t public_key[32];
    uint64_t threshold;
    FfiOption_Value balance;
} PoWClaimTargetStatus;

// Runtime state of unattended claiming. The tick is two fields because C can't
// hold the period inside the unit the way the node's Rust enum does.
typedef struct {
    bool is_armed;
    uint64_t tick;
    PoWAutoClaimTickUnit tick_unit;
    PoWClaimTargetStatus* targets;
    size_t targets_len;
} PoWAutoClaimStatus;

// Runtime state of the PoW service.
typedef struct {
    bool is_mining;
    bool are_rewards_enabled;
    PoWAutoClaimStatus auto_claim;
} PoWStatus;

typedef struct {
    uint32_t first_epoch;
    uint64_t slot_duration_ms;
    uint64_t slots_per_epoch;
} EraTiming;

typedef struct {
    int64_t genesis_time_unix;
    uint64_t current_slot;
    uint32_t current_epoch;
    EraTiming* era_timings;
    size_t era_timings_len;
} TimeInfo;

// What a node needs to take part in Blend.
typedef struct {
    uint64_t minimum_stake;
    uint32_t declaration_activation_delay_epochs;
    uint32_t withdrawal_unlock_delay_epochs;
    uint32_t inactivity_timeout_epochs;
    uint64_t minimum_network_size_for_rewards;
} BlendRequirements;

// A posted Blend withdrawal: its transaction and the epoch the locked note unlocks.
typedef struct {
    TxHash tx_hash;
    uint32_t unlocks_at_epoch;
} BlendWithdrawal;

// The activity epoch's network.
typedef struct {
    uint64_t size;
    uint64_t proofs;
} BlendNetwork;

// A node's estimated Blend reward for the activity epoch, based on the proofs submitted so far.
typedef struct {
    uint32_t activity_epoch;
    uint64_t pool;
    BlendNetwork network;
    bool in_activity_epoch;
    bool did_submit_proof;
    bool is_premium;
    uint64_t estimated_reward;
} BlendRewardEstimate;

typedef struct {
    bool is_some;
    BlendRewardEstimate value;
} FfiOption_BlendRewardEstimate;

// A node's Blend rewards: the key they are minted to and the estimate, absent while no epoch is paid out.
typedef struct {
    uint8_t zk_id[32];
    FfiOption_BlendRewardEstimate estimate;
} BlendRewards;

// Blend status enums. cbindgen prefixes DeclarationState and ProofStateKind with their name.
typedef enum {
    DeclarationState_NotDeclared,
    DeclarationState_Activating,
    DeclarationState_Active,
    DeclarationState_Inactive,
    DeclarationState_Withdrawn,
} DeclarationState;

typedef enum {
    ProofStateKind_Pending,
    ProofStateKind_Accepted,
    ProofStateKind_Failed,
    ProofStateKind_NotRequired,
} ProofStateKind;

typedef enum {
    NoProof,
    DeclarationNotFound,
    FundingFailed,
    TransactionBuildFailed,
    MempoolRejected,
    FirstEpoch,
    NetworkBelowMinimum,
    NotInActivityEpoch,
} ProofReason;

typedef struct { uint8_t _0[32]; } DeclarationId;
typedef struct { bool is_some; uint32_t value; } FfiOption_u32;
typedef struct { bool is_some; ProofReason value; } FfiOption_ProofReason;

typedef struct {
    ProofStateKind kind;
    FfiOption_ProofReason reason;
} ProofState;

typedef struct {
    char** locators;
    uintptr_t len;
} Locators;

typedef struct {
    uint8_t provider_id[32];
    uint8_t locked_note_id[32];
    Locators locators;
    uint8_t zk_id[32];
    uint32_t created_epoch;
    FfiOption_u32 withdraw_at;
} Declaration;

// The node's Blend declaration in the ledger.
typedef struct {
    DeclarationId id;
    Declaration declaration;
    uint32_t first_epoch_in_snapshot;
} DeclarationStatus;

typedef struct { bool is_some; DeclarationStatus value; } FfiOption_DeclarationStatus;

// The node's Blend activity proof for the activity epoch.
typedef struct {
    FfiOption_u32 activity_epoch;
    ProofState proof_state;
    uint32_t last_active_epoch;
    FfiOption_Value last_fee;
} ActivityStatus;

typedef struct { bool is_some; ActivityStatus value; } FfiOption_ActivityStatus;

typedef struct {
    uintptr_t total;
    uintptr_t healthy;
} EpochPeers;

typedef struct {
    EpochPeers epoch_peers;
    uintptr_t tokens_collected_in_current_epoch;
} CoreStatus;

typedef struct { bool is_some; CoreStatus value; } FfiOption_CoreStatus;

typedef struct {
    DeclarationState declaration_state;
    uint32_t current_epoch;
    FfiOption_DeclarationStatus declaration;
    FfiOption_ActivityStatus activity;
} SdpBlendStatus;

// The node's Blend status. core is set only on a core node.
typedef struct {
    SdpBlendStatus sdp;
    FfiOption_CoreStatus core;
} BlendStatus;

// libp2p connectivity counters (plain values, no free call needed)
typedef struct {
    size_t n_peers;
    uint32_t n_connections;
    uint32_t n_pending_connections;
    size_t n_discovered_peers;
} NetworkInfo;

typedef struct {
    char* blend;
    char* cryptarchia;
    char* kademlia;
    char* identify;
    char* chain_sync;
    char* mempool;
} ProtocolNames;

typedef struct {
    char* chain_id;
    uint32_t genesis_time;
    char* node_version;
    ProtocolNames protocol_names;
} DeploymentInfo;

// Result types (C++ structured bindings decompose these)
typedef struct { LogosBlockchainNode* value; OperationStatus error; } NodeResult;
typedef struct { uint64_t value; OperationStatus error; } BalanceResult;
typedef struct { Hash value; OperationStatus error; } TransferHashResult;
typedef struct { TxHash value; OperationStatus error; } FfiLeaderClaimResult;
typedef struct { Hash value; OperationStatus error; } FfiChannelDepositResult;
typedef struct { KnownAddresses value; OperationStatus error; } KnownAddressesResult;
typedef struct { WalletNotes value; OperationStatus error; } FfiWalletNotesResult;
typedef struct { LeaderAgedNotes value; OperationStatus error; } FfiLeaderAgedNotesResult;
typedef struct { ClaimableVouchers value; OperationStatus error; } FfiClaimableVouchersResult;
typedef struct { Hash value; OperationStatus error; } BlendHashResult;
typedef struct { char* value; OperationStatus error; } StringResult;
typedef struct { BlendRequirements value; OperationStatus error; } FfiBlendRequirementsResult;
typedef struct { BlendWithdrawal value; OperationStatus error; } FfiStatusResult_BlendWithdrawal;
typedef struct { BlendRewards value; OperationStatus error; } FfiBlendRewardsResult;
typedef struct { BlendStatus value; OperationStatus error; } FfiBlendStatusResult;
typedef struct { CryptarchiaInfo* value; OperationStatus error; } CryptarchiaInfoResult;
typedef struct { TimeInfo* value; OperationStatus error; } TimeInfoResult;
typedef struct { Hash value; OperationStatus error; } SubmitTransactionResult;
typedef struct { Hash value; OperationStatus error; } FfiPoWClaimResult;
typedef struct { PoWClaimableRewards value; OperationStatus error; } FfiPoWClaimableRewardsResult;
typedef struct { PoWStatus value; OperationStatus error; } FfiPoWStatusResult;
typedef struct { char* value; OperationStatus error; } FfiGetChainIdResult;
typedef struct { char* value; OperationStatus error; } FfiGetForkDigestResult;
typedef struct { char* value; OperationStatus error; } FfiGetOpenMetricsResult;
typedef struct { char* value; OperationStatus error; } FfiGetBuildVersionInfoResult;
typedef struct { NetworkInfo value; OperationStatus error; } FfiNetworkInfoResult;
typedef struct { DeploymentInfo* value; OperationStatus error; } FfiDeploymentInfoResult;

// Block event callback
typedef void (*BlockCallback)(const char* block_json);

// Status check
bool is_ok(const OperationStatus* status);

// Lifecycle
OperationStatus generate_user_config(GenerateConfigArgs args);
NodeResult start_lb_node(const char* config_path, const char* deployment);
FfiDeploymentInfoResult get_deployment_info(const char* config_path, const char* custom_deployment_path);
OperationStatus free_deployment_info(DeploymentInfo* info);
OperationStatus shutdown_node(LogosBlockchainNode* node);
OperationStatus subscribe_to_new_blocks(LogosBlockchainNode* node, BlockCallback callback);
// Streams: each event is a JSON C string; the callback is invoked exactly once
// with NULL when the stream ends.
OperationStatus subscribe_to_processed_blocks(LogosBlockchainNode* node, BlockCallback callback);
OperationStatus subscribe_to_lib_blocks(LogosBlockchainNode* node, BlockCallback callback);

// Config management
OperationStatus participate(
    const char* config_path,
    const char* output_dir,
    const char* external_address,
    const uint16_t* external_port);
StringResult show_config(const char* config_path);

// Keystore
StringResult generate_key(
    const char* keystore_path,
    KeyType key_type,
    const char* key_title);
OperationStatus add_key(
    const char* keystore_path,
    KeyType key_type,
    const char* key_hex,
    const char* key_title);
OperationStatus remove_key(
    const char* keystore_path,
    const char* key_title);

// Identity
StringResult get_peer_id(const char* config_path);

// Wallet
BalanceResult get_balance(LogosBlockchainNode* node, const uint8_t* address, const HeaderId* optional_tip);
TransferHashResult transfer_funds(LogosBlockchainNode* node, const TransferFundsArguments* args);
FfiLeaderClaimResult leader_claim(LogosBlockchainNode* node);
KnownAddressesResult get_known_addresses(LogosBlockchainNode* node);
OperationStatus free_known_addresses(KnownAddresses addrs);
FfiWalletNotesResult get_wallet_notes(
    LogosBlockchainNode* node,
    const uint8_t* wallet_address,
    const HeaderId* optional_tip);
OperationStatus free_wallet_notes(WalletNotes notes);
FfiLeaderAgedNotesResult get_leader_aged_notes(
    const LogosBlockchainNode* node,
    const HeaderId* optional_tip);
OperationStatus free_leader_aged_notes(LeaderAgedNotes notes);
StringResult wallet_fund_tx(LogosBlockchainNode* node, const char* request_json);

// Transactions
SubmitTransactionResult submit_signed_transaction(LogosBlockchainNode* node, const char* signed_tx_json);

// Channel
FfiChannelDepositResult channel_deposit(LogosBlockchainNode* node, const ChannelDepositArguments* arguments);
FfiChannelDepositResult channel_deposit_with_notes(
    LogosBlockchainNode* node,
    const ChannelDepositWithNotesArguments* arguments);
FfiClaimableVouchersResult get_claimable_vouchers(LogosBlockchainNode* node, const HeaderId* optional_tip);
OperationStatus free_claimable_vouchers(ClaimableVouchers vouchers);
StringResult get_channel_state(LogosBlockchainNode* node, const uint8_t* channel_id);

// Blend
BlendHashResult blend_join_as_core_node(
    LogosBlockchainNode* node,
    const char* locator,
    const uint8_t* locked_note_id);
StringResult blend_info(LogosBlockchainNode* node);
FfiBlendRequirementsResult blend_requirements(const LogosBlockchainNode* node);
FfiStatusResult_BlendWithdrawal blend_withdraw(const LogosBlockchainNode* node);
FfiBlendRewardsResult blend_rewards(const LogosBlockchainNode* node);
FfiBlendStatusResult blend_status(const LogosBlockchainNode* node);
OperationStatus free_blend_status(BlendStatus status);

// Chain
FfiGetChainIdResult get_chain_id(const LogosBlockchainNode* node);
FfiGetForkDigestResult get_fork_digest(const LogosBlockchainNode* node);
FfiGetOpenMetricsResult get_open_metrics(const LogosBlockchainNode* node);

// Version
FfiGetBuildVersionInfoResult get_build_version_info(void);

// Network
FfiNetworkInfoResult get_network_info(const LogosBlockchainNode* node);

// Explorer
StringResult get_block(LogosBlockchainNode* node, const HeaderId* header_id);
StringResult get_blocks(LogosBlockchainNode* node, uint64_t from_slot, uint64_t to_slot);
StringResult get_transaction(LogosBlockchainNode* node, const TxHash* tx_hash);

// Cryptarchia
CryptarchiaInfoResult get_cryptarchia_info(LogosBlockchainNode* node);
OperationStatus free_cryptarchia_info(CryptarchiaInfo* info);
StringResult get_block_events(LogosBlockchainNode* node, const HeaderId* header_id);

// Time
TimeInfoResult get_time_info(LogosBlockchainNode* node);
OperationStatus free_time_info(TimeInfo* info);

// Memory management
OperationStatus pow_start_mining(LogosBlockchainNode* node);
OperationStatus pow_stop_mining(LogosBlockchainNode* node);
OperationStatus pow_start_auto_claim(LogosBlockchainNode* node);
OperationStatus pow_stop_auto_claim(LogosBlockchainNode* node);
FfiPoWClaimResult pow_claim(LogosBlockchainNode* node, const uint8_t* claim_address);
FfiPoWClaimableRewardsResult pow_claimable_rewards(LogosBlockchainNode* node);
OperationStatus free_pow_claimable_rewards(PoWClaimableRewards rewards);
FfiPoWStatusResult pow_status(LogosBlockchainNode* node);
OperationStatus free_pow_status(PoWStatus status);
OperationStatus pow_set_mining_settings(const LogosBlockchainNode* node, const char* settings_json);
OperationStatus pow_set_auto_claim_settings(const LogosBlockchainNode* node, const char* settings_json);

OperationStatus free_cstring(char* s);
void free_operation_status(OperationStatus status);

#ifdef __cplusplus
}
#endif

#endif // LOGOS_BLOCKCHAIN_H
