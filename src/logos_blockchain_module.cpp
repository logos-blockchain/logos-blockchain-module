#include "logos_blockchain_module.h"

#include "user_config_reader.h"

#include <algorithm>
#include <boost/algorithm/hex.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <libfyaml.h>
#include <map>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

// Define static member
LogosBlockchainModule* LogosBlockchainModule::s_instance = nullptr;

namespace operation_status {
    // Takes the Rust-allocated message out of an OperationStatus and frees it.
    std::string take_message(OperationStatus& status) {
        std::string message = status.message ? status.message : "";
        free_operation_status(status);
        status.message = nullptr;
        return message;
    }
} // namespace operation_status

// Shorthands for building StdLogosResult values.
namespace result {
    StdLogosResult ok() {
        return {true};
    }

    template <typename T>
    StdLogosResult ok(T value) { // NOLINT(performance-unnecessary-value-param)
        return {true, std::move(value)};
    }

    StdLogosResult err(std::string message) {
        return {false, {}, std::move(message)};
    }

    StdLogosResult from_operation_status(OperationStatus& status) {
        if (is_ok(&status)) {
            return ok();
        }
        return err(operation_status::take_message(status));
    }
} // namespace result

namespace stream {
    // Subscribes unless already subscribed. The flag is set first so two callers can't both subscribe.
    static StdLogosResult subscribe(
        std::atomic<bool>& subscribed,
        const std::function<OperationStatus()>& subscribe_fn
    ) {
        bool expected = false;
        if (!subscribed.compare_exchange_strong(expected, true)) {
            return result::err("The stream is already subscribed.");
        }
        OperationStatus status = subscribe_fn();
        if (!is_ok(&status)) {
            subscribed = false;
        }
        return result::from_operation_status(status);
    }
} // namespace stream

namespace {
    // Rust `File::open` / `deserialize_config_at_path` only accept real filesystem paths. QML often
    // passes `file:///...` URLs; strip to a local path when applicable.
    std::string localPathFromFileUrl(const std::string& s) {
        if (s.size() >= 7 && s.substr(0, 7) == "file://")
            return s.substr(7);
        if (s.size() >= 5 && s.substr(0, 5) == "file:")
            return s.substr(5);
        return s;
    }

    // Fixes keystore permissions to match v0.5.0 requirements.
    // Older versions were not compatible.
    void restrict_keystore(const fs::path& config_path) {
        const fs::path keystore = config_path.parent_path() / "keystore.yaml";
        constexpr fs::perms others = fs::perms::group_all | fs::perms::others_all;
        std::error_code ec;
        const fs::file_status status = fs::status(keystore, ec);
        if (!fs::is_regular_file(status) || (status.permissions() & others) == fs::perms::none)
            return;
        fs::permissions(keystore, others, fs::perm_options::remove, ec);
        if (ec) {
            fprintf(stderr, "Could not restrict keystore %s: %s\n", keystore.c_str(), ec.message().c_str());
            return;
        }
        fprintf(
            stderr,
            "WARNING: other users could access keystore %s. It is now restricted to its owner.\n",
            keystore.c_str()
        );
    }

    // Use the C API type Hash (from logos_blockchain.h) to define address/hash byte size.
    constexpr int ADDRESS_BYTES = sizeof(Hash);
    constexpr int TX_HASH_BYTES = sizeof(TxHash);
    constexpr int ADDRESS_HEX_LEN = ADDRESS_BYTES * 2;

    std::vector<uint8_t> parse_address_hex(const std::string& address_hex) {
        std::string hex = address_hex;
        boost::algorithm::trim(hex);
        if (hex.size() >= 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X'))
            hex = hex.substr(2);
        if (static_cast<int>(hex.size()) != ADDRESS_HEX_LEN)
            return {};
        try {
            std::string decoded;
            boost::algorithm::unhex(hex.begin(), hex.end(), std::back_inserter(decoded));
            return {decoded.begin(), decoded.end()};
        } catch (const boost::algorithm::non_hex_input&) {
            return {};
        }
    }

    // Parse arbitrary-length hex (optional 0x prefix) into bytes. Unlike
    // parse_address_hex this does not enforce a fixed length; used for the
    // variable-length channel deposit metadata. Returns false on odd length or
    // non-hex input.
    bool parse_hex_bytes(const std::string& hex_in, std::vector<uint8_t>& out) {
        std::string hex = hex_in;
        boost::algorithm::trim(hex);
        if (hex.size() >= 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X'))
            hex = hex.substr(2);
        if (hex.size() % 2 != 0)
            return false;
        try {
            std::string decoded;
            boost::algorithm::unhex(hex.begin(), hex.end(), std::back_inserter(decoded));
            out.assign(decoded.begin(), decoded.end());
            return true;
        } catch (const boost::algorithm::non_hex_input&) {
            return false;
        }
    }

    std::string bytes_to_hex(const uint8_t* data, const size_t len) {
        std::string out;
        out.reserve(len * 2);
        boost::algorithm::hex_lower(data, data + len, std::back_inserter(out));
        return out;
    }

    // Older C bindings serialize block transactions with the canonical
    // envelope `id` but omit the same identity from `mantle_tx.hash`. Keep the
    // module response compatible with the HTTP block DTO without rewriting
    // otherwise untouched payloads.
    bool normalize_block_transaction_hashes(json& block) {
        if (!block.is_object()) {
            return false;
        }
        auto transactions = block.find("transactions");
        if (transactions == block.end() || !transactions->is_array()) {
            return false;
        }

        bool normalized = false;
        for (json& transaction : *transactions) {
            if (!transaction.is_object()) {
                continue;
            }
            const auto id = transaction.find("id");
            auto mantle_transaction = transaction.find("mantle_tx");
            if (id == transaction.end() || !id->is_string() || mantle_transaction == transaction.end() ||
                !mantle_transaction->is_object()) {
                continue;
            }

            const auto hash = mantle_transaction->find("hash");
            const bool missing_hash = hash == mantle_transaction->end() || hash->is_null() ||
                                      (hash->is_string() && hash->get<std::string>().empty());
            if (!missing_hash) {
                continue;
            }

            const std::vector<uint8_t> hash_bytes = parse_address_hex(id->get<std::string>());
            if (hash_bytes.empty()) {
                continue;
            }
            (*mantle_transaction)["hash"] = bytes_to_hex(hash_bytes.data(), hash_bytes.size());
            normalized = true;
        }
        return normalized;
    }

    // Maps an `ed25519`/`zk` string (case-insensitive) to the C KeyType enum.
    bool parse_key_type(const std::string& s, KeyType& out) {
        std::string lower = s;
        boost::algorithm::trim(lower);
        std::transform(lower.begin(), lower.end(), lower.begin(), [](const unsigned char c) {
            return std::tolower(c);
        });
        if (lower == "ed25519") {
            out = KeyType::Ed25519;
            return true;
        }
        if (lower == "zk") {
            out = KeyType::Zk;
            return true;
        }
        return false;
    }

    constexpr auto STATE_DIR = "state";

    // Path to the node's state persistence directory
    //
    // This is not authoritative, just expected.
    // The true authoritative path is the one set in the config.
    fs::path state_dir(const std::string& persistence_path) {
        return fs::path(persistence_path) / STATE_DIR;
    }

    // Wrapper that owns data and provides GenerateConfigArgs
    struct OwnedGenerateConfigArgs {
        std::vector<std::string> initial_peers;
        std::vector<const char*> initial_peers_ptrs;
        uint32_t initial_peers_count;
        std::string output;
        uint16_t net_port;
        uint16_t blend_port;
        std::string http_addr;
        std::string external_address;
        std::string state_path;
        std::string storage_path;
        std::string logs_path;
        bool skip_ibd;
        std::string log_filter;
        std::string kms_file;

        // The FFI struct with pointers into owned data
        GenerateConfigArgs ffi_args{};

        // Constructor that populates both owned data and FFI struct from JSON
        explicit OwnedGenerateConfigArgs(const json& args) {
            // initial_peers (JSON array -> const char**)
            if (args.contains("initial_peers") && args["initial_peers"].is_array()) {
                for (const auto& peer : args["initial_peers"]) {
                    initial_peers.push_back(peer.get<std::string>());
                }
                initial_peers_count = static_cast<uint32_t>(initial_peers.size());

                for (const std::string& data : initial_peers) {
                    initial_peers_ptrs.push_back(data.c_str());
                }

                ffi_args.initial_peers = initial_peers_ptrs.data();
                ffi_args.initial_peers_count = &initial_peers_count;
            } else {
                ffi_args.initial_peers = nullptr;
                ffi_args.initial_peers_count = nullptr;
            }

            // output (string -> const char*)
            if (args.contains("output") && args["output"].is_string()) {
                output = args["output"].get<std::string>();
                ffi_args.output = output.c_str();
            } else {
                ffi_args.output = nullptr;
            }

            // net_port (int -> const uint16_t*)
            if (args.contains("net_port") && args["net_port"].is_number_integer()) {
                net_port = static_cast<uint16_t>(args["net_port"].get<int>());
                ffi_args.net_port = &net_port;
            } else {
                ffi_args.net_port = nullptr;
            }

            // blend_port (int -> const uint16_t*)
            if (args.contains("blend_port") && args["blend_port"].is_number_integer()) {
                blend_port = static_cast<uint16_t>(args["blend_port"].get<int>());
                ffi_args.blend_port = &blend_port;
            } else {
                ffi_args.blend_port = nullptr;
            }

            // http_addr (string -> const char*)
            if (args.contains("http_addr") && args["http_addr"].is_string()) {
                http_addr = args["http_addr"].get<std::string>();
                ffi_args.http_addr = http_addr.c_str();
            } else {
                ffi_args.http_addr = nullptr;
            }

            // external_address (string -> const char*)
            if (args.contains("external_address") && args["external_address"].is_string()) {
                external_address = args["external_address"].get<std::string>();
                ffi_args.external_address = external_address.c_str();
            } else {
                ffi_args.external_address = nullptr;
            }

            // state_path (string -> const char*)
            if (args.contains("state_path") && args["state_path"].is_string()) {
                state_path = args["state_path"].get<std::string>();
                ffi_args.state_path = state_path.c_str();
            } else {
                ffi_args.state_path = nullptr;
            }

            // storage_path (string -> const char*) — maps to storage.backend.folder_name
            if (args.contains("storage_path") && args["storage_path"].is_string()) {
                storage_path = args["storage_path"].get<std::string>();
                ffi_args.storage_path = storage_path.c_str();
            } else {
                ffi_args.storage_path = nullptr;
            }

            // logs_path (string -> const char*) — maps to tracing.logger.file.directory
            if (args.contains("logs_path") && args["logs_path"].is_string()) {
                logs_path = args["logs_path"].get<std::string>();
                ffi_args.logs_path = logs_path.c_str();
            } else {
                ffi_args.logs_path = nullptr;
            }

            // skip_ibd (bool -> const bool*)
            if (args.contains("skip_ibd") && args["skip_ibd"].is_boolean()) {
                skip_ibd = args["skip_ibd"].get<bool>();
                ffi_args.skip_ibd = &skip_ibd;
            } else {
                ffi_args.skip_ibd = nullptr;
            }

            // log_filter (string -> const char*)
            if (args.contains("log_filter") && args["log_filter"].is_string()) {
                log_filter = args["log_filter"].get<std::string>();
                ffi_args.log_filter = log_filter.c_str();
            } else {
                ffi_args.log_filter = nullptr;
            }

            // kms_file (string -> const char*)
            if (args.contains("kms_file") && args["kms_file"].is_string()) {
                kms_file = args["kms_file"].get<std::string>();
                ffi_args.kms_file = kms_file.c_str();
            } else {
                ffi_args.kms_file = nullptr;
            }
        }
    };

    // Whether wallet.known_keys maps any entry to `value`. The wallet only
    // indexes keys it is told to track.
    bool tracks_key(const UserConfigReader& config, const std::string& value) {
        const std::vector<UserConfigReader::Entry> keys = config.entriesAt("/wallet/known_keys");
        return std::any_of(keys.begin(), keys.end(), [&value](const UserConfigReader::Entry& e) {
            return e.second == value;
        });
    }

    // One validated auto-claim destination, in the shape the node's config uses.
    struct ClaimTargetEntry {
        std::string public_key;
        uint64_t threshold;
    };

    // Canonicalises one target against an already-read config. An empty key
    // resolves to the leader's funding key, which PoS stakes from. Checked
    // against wallet.known_keys the way the node's own validate_claim_targets
    // does, so a config that would fail to boot is an error the caller can still
    // act on.
    bool canonical_claim_target(
        const UserConfigReader& config,
        const std::string& config_path,
        const std::string& requested_hex,
        std::string& out_hex,
        std::string& error
    ) {
        std::string target_hex = requested_hex;
        boost::algorithm::trim(target_hex);
        if (target_hex.empty()) {
            target_hex = config.scalarAt("/cryptarchia/leader/wallet/funding_pk");
            if (target_hex.empty()) {
                error = "cryptarchia.leader.wallet.funding_pk not found in " + config_path + ".";
                return false;
            }
        }

        // Canonicalise before comparing and writing: the caller may pass a 0x
        // prefix or upper case, neither of which the node's own config uses.
        const std::vector<uint8_t> target_bytes = parse_address_hex(target_hex);
        if (static_cast<int>(target_bytes.size()) != ADDRESS_BYTES) {
            error = "Invalid claim address (64 hex characters or empty).";
            return false;
        }
        out_hex = bytes_to_hex(target_bytes.data(), target_bytes.size());

        // A wallet section that is not a mapping would read as holding no keys,
        // rejecting every target as untracked. Say what is actually wrong.
        if (!config.isMappingAt("/wallet/known_keys")) {
            error = "wallet.known_keys in " + config_path + " is not a block mapping.";
            return false;
        }

        // The wallet only indexes keys it is told to track; the node aborts
        // startup rather than claim into an unlisted one.
        if (!tracks_key(config, out_hex)) {
            error =
                "Claim address " + out_hex + " is not in wallet.known_keys, so the node would refuse to start.";
            return false;
        }
        return true;
    }

    // A u64 does not survive a round trip through QML's doubles, so thresholds
    // arrive as text; accept a JSON number too for callers that can send one.
    bool parse_threshold(const nlohmann::json& raw, uint64_t& out, std::string& error) {
        if (raw.is_number_unsigned()) {
            out = raw.get<uint64_t>();
            return true;
        }
        if (!raw.is_string()) {
            error = "threshold must be a non-negative integer or a decimal string.";
            return false;
        }
        std::string text = raw.get<std::string>();
        boost::algorithm::trim(text);
        const char* const begin = text.data();
        const char* const end = begin + text.size();
        const auto [ptr, ec] = std::from_chars(begin, end, out);
        if (ec != std::errc() || ptr != end) {
            error = "Invalid threshold '" + text + "'.";
            return false;
        }
        return true;
    }

    // Absent and Null are distinct: Absent means "leave this alone", and
    // max_threads is an Option on the node's side, so null is a real value.
    // Non-Option fields reject Null rather than write a config that then fails
    // to deserialize at startup.
    enum class FieldState { Absent, Null, Set };

    bool read_optional_u64(
        const nlohmann::json& obj,
        const char* key,
        uint64_t& out,
        FieldState& state,
        std::string& error
    ) {
        const auto it = obj.find(key);
        if (it == obj.end()) {
            state = FieldState::Absent;
            return true;
        }
        if (it->is_null()) {
            state = FieldState::Null;
            return true;
        }
        state = FieldState::Set;
        if (!parse_threshold(*it, out, error)) {
            error = std::string(key) + ": " + error;
            return false;
        }
        return true;
    }

    // Rejects field names this API does not know, so a typo like "max_thread" is
    // not dropped and reported back as a successful write. Matches the node's own
    // OnUnknownKeys::Fail.
    bool reject_unknown_fields(
        const nlohmann::json& obj,
        const std::vector<std::string>& known,
        const std::string& what,
        std::string& error
    ) {
        std::string unknown;
        size_t count = 0;
        for (const auto& item : obj.items()) {
            if (std::find(known.begin(), known.end(), item.key()) != known.end())
                continue;
            if (count > 0)
                unknown += ", ";
            unknown += item.key();
            ++count;
        }
        if (count == 0) {
            return true;
        }
        error = "Unknown " + what + (count > 1 ? " fields: " : " field: ") + unknown + ".";
        return false;
    }

    // The pow section as a YAML fragment carrying only the fields the caller
    // set. merge_yaml_mapping merges it key by key, so an omitted field is left
    // alone and a list is replaced whole — which is exactly the contract this
    // API promises. Empty parents are never emitted: `mining:` with nothing
    // under it is a null, and merging a null would wipe the section.
    std::string pow_fragment(
        const std::string& max_threads, const std::string& max_tickets,
        const std::string& tick_seconds, const std::vector<ClaimTargetEntry>* targets
    ) {
        std::string mining;
        if (!max_threads.empty())
            mining += "    max_threads: " + max_threads + "\n";
        if (!max_tickets.empty())
            mining += "    max_tickets_per_block: " + max_tickets + "\n";

        std::string auto_claim;
        if (!tick_seconds.empty()) {
            auto_claim += "    tick:\n";
            auto_claim += "      unit: seconds\n";
            auto_claim += "      value: " + tick_seconds + "\n";
        }
        if (targets) {
            if (targets->empty()) {
                auto_claim += "    targets: []\n";
            } else {
                auto_claim += "    targets:\n";
                for (const ClaimTargetEntry& target : *targets) {
                    auto_claim += "    - public_key: " + target.public_key + "\n";
                    auto_claim += "      threshold: " + std::to_string(target.threshold) + "\n";
                }
            }
        }

        std::string yaml = "pow:\n";
        if (!mining.empty())
            yaml += "  mining:\n" + mining;
        if (!auto_claim.empty())
            yaml += "  auto_claim:\n" + auto_claim;
        return yaml;
    }

    // Applies a YAML fragment onto the config file, rewriting it in place. The
    // whole document is re-emitted, with the original block style and tags kept,
    // and swapped in with a rename so a failed write leaves the file as it was.
    bool merge_fragment_into_file(const fs::path& config, const std::string& fragment, std::string& error) {
        fy_document* doc = fy_document_build_from_file(nullptr, config.string().c_str());
        if (!doc) {
            error = "Failed to parse " + config.string() + " as YAML.";
            return false;
        }
        fy_document* extra = fy_document_build_from_string(nullptr, fragment.data(), fragment.size());
        if (!extra) {
            fy_document_destroy(doc);
            error = "Internal error: the pow fragment is not valid YAML.";
            return false;
        }

        fy_node* root = fy_document_root(doc);
        const bool merged = root && fy_node_is_mapping(root) && fy_node_is_mapping(fy_document_root(extra)) &&
                            merge_yaml_mapping(doc, root, fy_document_root(extra));
        char* text = merged ? fy_emit_document_to_string(doc, FYECF_DEFAULT) : nullptr;
        fy_document_destroy(extra);
        fy_document_destroy(doc);
        if (!text) {
            error = "Failed to merge the pow section into " + config.string() + ".";
            return false;
        }

        const fs::path tmp = config.string() + ".tmp";
        bool written = false;
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out << text;
            written = static_cast<bool>(out);
        }
        free(text);
        std::error_code ec;
        if (written)
            fs::rename(tmp, config, ec);
        if (!written || ec) {
            fs::remove(tmp, ec);
            error = "Failed to write " + config.string() + ".";
            return false;
        }
        return true;
    }

    json blend_requirements_to_json(const BlendRequirements& requirements) {
        // Value is u64; serialized as a string to avoid JSON number precision loss.
        return {
            {"minimum_stake", std::to_string(requirements.minimum_stake)},
            {"declaration_activation_delay_epochs", requirements.declaration_activation_delay_epochs},
            {"withdrawal_unlock_delay_epochs", requirements.withdrawal_unlock_delay_epochs},
            {"inactivity_timeout_epochs", requirements.inactivity_timeout_epochs},
            {"minimum_network_size_for_rewards", requirements.minimum_network_size_for_rewards},
        };
    }

    json blend_withdrawal_to_json(const BlendWithdrawal& withdrawal) {
        return {
            {"tx_hash", bytes_to_hex(withdrawal.tx_hash, TX_HASH_BYTES)},
            {"unlocks_at_epoch", withdrawal.unlocks_at_epoch},
        };
    }

    json blend_rewards_to_json(const BlendRewards& rewards) {
        json estimate = nullptr;
        if (rewards.estimate.is_some) {
            const BlendRewardEstimate& value = rewards.estimate.value;
            // Values are u64; serialized as strings to avoid JSON number precision loss.
            estimate = {
                {"activity_epoch", value.activity_epoch},
                {"pool", std::to_string(value.pool)},
                {"network", {{"size", value.network.size}, {"proofs", value.network.proofs}}},
                {"in_activity_epoch", value.in_activity_epoch},
                {"did_submit_proof", value.did_submit_proof},
                {"is_premium", value.is_premium},
                {"estimated_reward", std::to_string(value.estimated_reward)},
            };
        }
        return {
            {"zk_id", bytes_to_hex(rewards.zk_id, ADDRESS_BYTES)},
            {"estimate", std::move(estimate)},
        };
    }

    json declaration_state_name(const DeclarationState state) {
        switch (state) {
            case DeclarationState_NotDeclared: return "not_declared";
            case DeclarationState_Activating: return "activating";
            case DeclarationState_Active: return "active";
            case DeclarationState_Inactive: return "inactive";
            case DeclarationState_Withdrawn: return "withdrawn";
        }
        return nullptr;
    }

    json proof_state_kind_name(const ProofStateKind kind) {
        switch (kind) {
            case ProofStateKind_Pending: return "pending";
            case ProofStateKind_Accepted: return "accepted";
            case ProofStateKind_Failed: return "failed";
            case ProofStateKind_NotRequired: return "not_required";
        }
        return nullptr;
    }

    json proof_reason_name(const ProofReason reason) {
        switch (reason) {
            case NoProof: return "no_proof";
            case DeclarationNotFound: return "declaration_not_found";
            case FundingFailed: return "funding_failed";
            case TransactionBuildFailed: return "transaction_build_failed";
            case MempoolRejected: return "mempool_rejected";
            case FirstEpoch: return "first_epoch";
            case NetworkBelowMinimum: return "network_below_minimum";
            case NotInActivityEpoch: return "not_in_activity_epoch";
        }
        return nullptr;
    }

    json optional_u32(const FfiOption_u32& option) {
        return option.is_some ? json(option.value) : json(nullptr);
    }

    json blend_status_to_json(const BlendStatus& status) {
        const SdpBlendStatus& sdp_status = status.sdp;
        json sdp;
        sdp["declaration_state"] = declaration_state_name(sdp_status.declaration_state);
        sdp["current_epoch"] = sdp_status.current_epoch;

        sdp["declaration"] = nullptr;
        if (sdp_status.declaration.is_some) {
            const DeclarationStatus& declaration_status = sdp_status.declaration.value;
            const Declaration& declaration = declaration_status.declaration;
            json locators = json::array();
            for (size_t i = 0; i < declaration.locators.len; ++i) {
                locators.push_back(declaration.locators.locators[i]);
            }
            sdp["declaration"] = {
                {"id", bytes_to_hex(declaration_status.id._0, sizeof(declaration_status.id._0))},
                {"declaration",
                 {
                     {"provider_id", bytes_to_hex(declaration.provider_id, ADDRESS_BYTES)},
                     {"locked_note_id", bytes_to_hex(declaration.locked_note_id, ADDRESS_BYTES)},
                     {"locators", std::move(locators)},
                     {"zk_id", bytes_to_hex(declaration.zk_id, ADDRESS_BYTES)},
                     {"created_epoch", declaration.created_epoch},
                     {"withdraw_at", optional_u32(declaration.withdraw_at)},
                 }},
                {"first_epoch_in_snapshot", declaration_status.first_epoch_in_snapshot},
            };
        }

        sdp["activity"] = nullptr;
        if (sdp_status.activity.is_some) {
            const ActivityStatus& activity = sdp_status.activity.value;
            const ProofState& proof_state = activity.proof_state;
            // Value is u64; serialized as a string to avoid JSON number precision loss.
            sdp["activity"] = {
                {"activity_epoch", optional_u32(activity.activity_epoch)},
                {"proof_state",
                 {
                     {"kind", proof_state_kind_name(proof_state.kind)},
                     {"reason", proof_state.reason.is_some ? proof_reason_name(proof_state.reason.value) : json(nullptr)},
                 }},
                {"last_active_epoch", activity.last_active_epoch},
                {"last_fee", activity.last_fee.is_some ? json(std::to_string(activity.last_fee.value)) : json(nullptr)},
            };
        }

        json core = nullptr;
        if (status.core.is_some) {
            const CoreStatus& core_status = status.core.value;
            core = {
                {"epoch_peers",
                 {
                     {"total", static_cast<uint64_t>(core_status.epoch_peers.total)},
                     {"healthy", static_cast<uint64_t>(core_status.epoch_peers.healthy)},
                 }},
                {"tokens_collected_in_current_epoch",
                 static_cast<uint64_t>(core_status.tokens_collected_in_current_epoch)},
            };
        }
        return {{"sdp", std::move(sdp)}, {"core", std::move(core)}};
    }
} // namespace

void LogosBlockchainModule::on_new_block_callback(const char* block) {
    if (!s_instance) {
        return;
    }
    if (!block) {
        fprintf(stderr, "New block stream ended.\n");
        s_instance->is_new_blocks_subscribed = false;
        s_instance->newBlock("null");
        return;
    }
    fprintf(stderr, "Received new block: %s\n", block);
    json j;
    j["block"] = std::string(block);
    s_instance->newBlock(j.dump());
    // SAFETY:
    // We are getting an owned pointer here which is freed after this callback is called, so there is no need to
    // free the resource here as we are copying the data!
}

// The stream callbacks pass the FFI's JSON through unwrapped (it is already a
// complete JSON document with the node's HTTP stream schema). A NULL pointer
// means the stream ended; it is forwarded as the JSON literal `null` so
// termination stays in-band on the same event.

void LogosBlockchainModule::on_processed_block_callback(const char* event) {
    if (!s_instance) {
        return;
    }
    if (!event) {
        fprintf(stderr, "Processed block stream ended.\n");
        s_instance->is_processed_blocks_subscribed = false;
        s_instance->processedBlock("null");
        return;
    }
    s_instance->processedBlock(std::string(event));
}

void LogosBlockchainModule::on_lib_block_callback(const char* event) {
    if (!s_instance) {
        return;
    }
    if (!event) {
        fprintf(stderr, "LIB block stream ended.\n");
        s_instance->is_lib_blocks_subscribed = false;
        s_instance->libBlock("null");
        return;
    }
    s_instance->libBlock(std::string(event));
}

LogosBlockchainModule::LogosBlockchainModule() {
    node = nullptr;
}

LogosBlockchainModule::~LogosBlockchainModule() {
    s_instance = nullptr;
    if (node) {
        (void)stop();
    }
}

// ---- Node ----

// Lifecycle

StdLogosResult LogosBlockchainModule::generate_user_config(const std::string& json_args) const {
    json parsed_args;
    try {
        parsed_args = json::parse(json_args);
    } catch (const json::parse_error& e) {
        fprintf(stderr, "Failed to parse JSON args: %s\n", e.what());
        return result::err(std::string("Failed to parse JSON args: ") + e.what());
    }

    // When the caller passes `"use_persistence_paths": true`, state and logs go under
    // the instance's persistence directory, unless the caller already set them.
    bool use_persistence_paths = false;
    if (const auto it = parsed_args.find("use_persistence_paths"); it != parsed_args.end() && it->is_boolean()) {
        use_persistence_paths = it->get<bool>();
    }
    parsed_args.erase("use_persistence_paths"); // not an FFI field

    if (use_persistence_paths) {
        const std::string& persistence = instancePersistencePath();
        if (!persistence.empty()) {
            const fs::path base(persistence);
            // Only fill a path the caller didn't pin (non-empty string wins).
            const auto set_if_absent = [&parsed_args](const char* key, const std::string& value) {
                const bool provided = parsed_args.contains(key) && parsed_args[key].is_string() &&
                                      !parsed_args[key].get<std::string>().empty();
                if (!provided)
                    parsed_args[key] = value;
            };
            set_if_absent("state_path", state_dir(persistence).string());
            set_if_absent("logs_path", (base / "logs").string());

            // The config file itself is written under the same base, using the
            // caller's path as the relative part below it ("config/user_config.yaml"
            // → "<base>/config/user_config.yaml"). Absolute / root-anchored inputs
            // (e.g. "//user_config.yaml" from QDir::currentPath()=="/") are treated
            // as relative to the base; a missing output defaults to
            // "<base>/user_config.yaml".
            fs::path output_rel = "user_config.yaml";
            if (parsed_args.contains("output") && parsed_args["output"].is_string() &&
                !parsed_args["output"].get<std::string>().empty()) {
                const fs::path given(localPathFromFileUrl(parsed_args["output"].get<std::string>()));
                const fs::path rel = given.relative_path();
                output_rel = rel.empty() ? given.filename() : rel;
                if (output_rel.empty())
                    output_rel = "user_config.yaml";
            }
            parsed_args["output"] = (base / output_rel).lexically_normal().string();

            fprintf(
                stderr,
                "generate_user_config: routing output/state/logs under instance persistence path: %s\n",
                persistence.c_str()
            );
        } else {
            fprintf(
                stderr,
                "generate_user_config: use_persistence_paths requested but no instance persistence path is set; "
                "leaving paths unchanged.\n"
            );
        }
    }

    // The path the config is actually written to (after any persistence routing).
    // Returned to the caller so it can hand the exact path to start(). Empty only
    // when no output was given and no routing applied (the node wrote its own
    // default relative to the cwd, which the module can't resolve).
    std::string resolved_output;
    if (parsed_args.contains("output") && parsed_args["output"].is_string())
        resolved_output = parsed_args["output"].get<std::string>();

    const OwnedGenerateConfigArgs owned_args(parsed_args);

    restrict_keystore(resolved_output);
    OperationStatus status = ::generate_user_config(owned_args.ffi_args);
    if (!is_ok(&status)) {
        return result::err(operation_status::take_message(status));
    }

    return result::ok(resolved_output);
}

StdLogosResult LogosBlockchainModule::start(const std::string& config_path, const std::string& deployment) {
    if (node) {
        if (!node_stopped_by_itself()) {
            fprintf(stderr, "Could not execute the operation: The node is already running.\n");
            return result::err("The node is already running.");
        }
        const std::string reason = release_node();
        fprintf(stderr, "The node had stopped by itself; released it before starting again%s%s\n",
                reason.empty() ? "." : ": ", reason.c_str());
    }

    std::string effective_config_path = config_path;

    if (effective_config_path.empty()) {
        const char* env = std::getenv("LB_CONFIG_PATH");
        if (env && *env) {
            effective_config_path = env;
            fprintf(stderr, "Using config from LB_CONFIG_PATH: %s\n", effective_config_path.c_str());
        } else {
            fprintf(stderr, "Config path was not specified and LB_CONFIG_PATH is not set.\n");
            return result::err("Config path was not specified and LB_CONFIG_PATH is not set.");
        }
    }

    effective_config_path = localPathFromFileUrl(effective_config_path);
    const std::string deployment_path = localPathFromFileUrl(deployment);

    const char* config_path_ptr = effective_config_path.empty() ? nullptr : effective_config_path.c_str();
    const char* deployment_ptr = deployment_path.empty() ? nullptr : deployment_path.c_str();

    restrict_keystore(effective_config_path);
    auto [value, error] = start_lb_node(config_path_ptr, deployment_ptr);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    node = value;
    if (node) {
        node_config_path = effective_config_path;
    }

    if (!node) {
        return result::err("Could not subscribe to block events: the node is not running.");
    }

    s_instance = this;
    if (StdLogosResult rc = subscribe_to_new_blocks(); !rc.success) {
        return rc;
    }
    if (StdLogosResult rc = subscribe_to_processed_blocks(); !rc.success) {
        return rc;
    }
    return subscribe_to_lib_blocks();
}

StdLogosResult LogosBlockchainModule::subscribe_to_new_blocks() {
    if (!node) {
        return result::err("The node is not running.");
    }
    return stream::subscribe(is_new_blocks_subscribed, [this] {
        return ::subscribe_to_new_blocks(node, on_new_block_callback);
    });
}

StdLogosResult LogosBlockchainModule::subscribe_to_processed_blocks() {
    if (!node) {
        return result::err("The node is not running.");
    }
    return stream::subscribe(is_processed_blocks_subscribed, [this] {
        return ::subscribe_to_processed_blocks(node, on_processed_block_callback);
    });
}

StdLogosResult LogosBlockchainModule::subscribe_to_lib_blocks() {
    if (!node) {
        return result::err("The node is not running.");
    }
    return stream::subscribe(is_lib_blocks_subscribed, [this] {
        return ::subscribe_to_lib_blocks(node, on_lib_block_callback);
    });
}

StdLogosResult LogosBlockchainModule::stop() {
    if (!node) {
        fprintf(stderr, "Could not execute the operation: The node is not running.\n");
        return result::err("The node is not running.");
    }

    const std::string failure = release_node();
    if (!failure.empty()) {
        fprintf(stderr, "Could not stop the node: %s\n", failure.c_str());
    }
    return result::ok();
}

bool LogosBlockchainModule::node_stopped_by_itself() const {
    // The time service answers at once; the chain service can be busy replaying blocks.
    auto [value, error] = ::get_time_info(node);
    if (is_ok(&error)) {
        OperationStatus free_status = free_time_info(value);
        if (!is_ok(&free_status)) {
            operation_status::take_message(free_status);
        }
        return false;
    }
    // Any other failure may come from a node that still runs: never released here.
    const bool stopped = error.code == NodeStopped;
    operation_status::take_message(error);
    return stopped;
}

std::string LogosBlockchainModule::release_node() {
    s_instance = nullptr;

    OperationStatus status = shutdown_node(node);
    const std::string failure = is_ok(&status) ? std::string() : operation_status::take_message(status);

    node = nullptr;
    node_config_path.clear();
    is_new_blocks_subscribed = false;
    is_processed_blocks_subscribed = false;
    is_lib_blocks_subscribed = false;
    return failure;
}

// State management

StdLogosResult LogosBlockchainModule::does_state_exist() const {
    const std::string& persistence_path = instancePersistencePath();
    if (persistence_path.empty()) {
        return result::err("This instance has no persistence path, so the module laid out no state directory.");
    }

    const fs::path state_path = state_dir(persistence_path);

    std::error_code error_code;
    const bool does_exist = fs::exists(state_path, error_code);
    if (error_code) {
        return result::err("Failed to check " + state_path.string() + ": " + error_code.message());
    }

    return result::ok(does_exist);
}

StdLogosResult LogosBlockchainModule::purge_state() const {
    if (node) {
        fprintf(stderr, "Could not purge state: the node is running.\n");
        return result::err("The node is running. Stop it before purging state.");
    }

    const std::string& persistence_path = instancePersistencePath();
    if (persistence_path.empty()) {
        return result::err("This instance has no persistence path, so the module laid out no state directory.");
    }

    const fs::path state_path = state_dir(persistence_path);
    std::error_code error_code;
    fs::remove_all(state_path, error_code);
    if (error_code) {
        fprintf(stderr, "Failed to purge %s: %s\n", state_path.string().c_str(), error_code.message().c_str());
        return result::err("Failed to remove " + state_path.string() + ": " + error_code.message());
    }

    return result::ok();
}

// Config management

StdLogosResult LogosBlockchainModule::participate(
    const std::string& config_path,
    const std::string& output_dir,
    const std::string& external_address,
    const uint64_t external_port
) {
    if (external_port > UINT16_MAX) {
        return result::err("Invalid external_port (65535 at most, 0 for none).");
    }
    const std::string config = localPathFromFileUrl(config_path);
    const std::string output = localPathFromFileUrl(output_dir);
    const char* external_address_ptr = external_address.empty() ? nullptr : external_address.c_str();
    const uint16_t port = static_cast<uint16_t>(external_port);
    const uint16_t* external_port_ptr = port == 0 ? nullptr : &port;

    restrict_keystore(config);
    OperationStatus status = ::participate(config.c_str(), output.c_str(), external_address_ptr, external_port_ptr);
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::show_config(const std::string& config_path) {
    const std::string config = localPathFromFileUrl(config_path);

    restrict_keystore(config);
    auto [value, error] = ::show_config(config.c_str());
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free config string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

// Keystore

StdLogosResult LogosBlockchainModule::generate_key(
    const std::string& keystore_path,
    const std::string& key_type,
    const std::string& key_title
) {
    KeyType type{};
    if (!parse_key_type(key_type, type)) {
        return result::err(R"(Invalid key_type (expected "ed25519" or "zk").)");
    }

    const std::string keystore = localPathFromFileUrl(keystore_path);
    const char* key_title_ptr = key_title.empty() ? nullptr : key_title.c_str();

    auto [value, error] = ::generate_key(keystore.c_str(), type, key_title_ptr);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    const std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free key id string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(out);
}

StdLogosResult LogosBlockchainModule::add_key(
    const std::string& keystore_path,
    const std::string& key_type,
    const std::string& key_hex,
    const std::string& key_title
) {
    KeyType type{};
    if (!parse_key_type(key_type, type)) {
        fprintf(stderr, "Invalid key_type (expected \"ed25519\" or \"zk\").\n");
        return result::err(R"(Invalid key_type (expected "ed25519" or "zk").)");
    }

    const std::string keystore = localPathFromFileUrl(keystore_path);
    const char* key_title_ptr = key_title.empty() ? nullptr : key_title.c_str();

    OperationStatus status = ::add_key(keystore.c_str(), type, key_hex.c_str(), key_title_ptr);
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::remove_key(const std::string& keystore_path, const std::string& key_title) {
    const std::string keystore = localPathFromFileUrl(keystore_path);

    OperationStatus status = ::remove_key(keystore.c_str(), key_title.c_str());
    return result::from_operation_status(status);
}

// Identity
StdLogosResult LogosBlockchainModule::pow_configure(
    const std::string& config_path,
    const std::string& config_json
) {
    const fs::path config = localPathFromFileUrl(config_path);
    if (config.empty()) {
        return result::err("Config path was not specified.");
    }

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(config_json);
    } catch (const nlohmann::json::exception& e) {
        return result::err(std::string("Invalid PoW config JSON: ") + e.what());
    }
    if (!parsed.is_object()) {
        return result::err("config_json must be a JSON object.");
    }

    std::string error;
    if (!reject_unknown_fields(
            parsed,
            {"max_threads", "max_tickets_per_block", "tick_seconds", "auto_claim_targets"},
            "PoW config", error
        )) {
        return result::err(std::move(error));
    }

    UserConfigReader reader;
    if (!reader.load(config, error)) {
        return result::err(std::move(error));
    }

    // Everything is validated against the file as read before anything is
    // written. The write itself is one rewrite of the file, so a rejected
    // field cannot leave the accepted ones applied.
    struct ScalarField {
        const char* name;
        bool nullable;
    };
    static constexpr ScalarField kScalars[] = {
        {"max_threads", true},
        {"max_tickets_per_block", false},
        {"tick_seconds", false},
    };
    enum ScalarIndex { MaxThreads, MaxTickets, TickSeconds, ScalarCount };

    uint64_t values[ScalarCount] = {};
    FieldState states[ScalarCount] = {};
    for (size_t i = 0; i < ScalarCount; ++i) {
        const ScalarField& field = kScalars[i];
        if (!read_optional_u64(parsed, field.name, values[i], states[i], error)) {
            return result::err(std::move(error));
        }
        if (!field.nullable && states[i] == FieldState::Null) {
            return result::err(
                std::string(field.name) + " cannot be null; omit it to leave it unchanged."
            );
        }
        if (states[i] == FieldState::Set && values[i] == 0) {
            return result::err(
                "Invalid " + std::string(field.name) + " (must be at least 1" +
                (field.nullable ? ", or null for automatic" : "") + ")."
            );
        }
    }

    const uint64_t max_threads = values[MaxThreads];
    const uint64_t max_tickets = values[MaxTickets];
    const uint64_t tick_seconds = values[TickSeconds];
    const FieldState max_threads_state = states[MaxThreads];

    const bool has_max_threads = states[MaxThreads] != FieldState::Absent;
    const bool has_max_tickets = states[MaxTickets] != FieldState::Absent;
    const bool has_tick = states[TickSeconds] != FieldState::Absent;

    // Absent leaves the existing target list alone; an empty array clears it,
    // which is how auto-claim is turned off.
    std::vector<ClaimTargetEntry> targets;
    const auto targets_it = parsed.find("auto_claim_targets");
    const bool has_targets = targets_it != parsed.end() && !targets_it->is_null();
    if (has_targets) {
        if (!targets_it->is_array()) {
            return result::err("auto_claim_targets must be a JSON array.");
        }
        targets.reserve(targets_it->size());
        for (const nlohmann::json& entry : *targets_it) {
            if (!entry.is_object()) {
                return result::err("Each target must be an object with public_key and threshold.");
            }
            if (!reject_unknown_fields(entry, {"public_key", "threshold"}, "claim target", error)) {
                return result::err(std::move(error));
            }
            const auto key = entry.find("public_key");
            if (key == entry.end() || key->is_null()) {
                return result::err(
                    "Each target needs a public_key (an empty string means the leader's funding key)."
                );
            }
            if (!key->is_string()) {
                return result::err("public_key must be a string.");
            }
            const std::string requested = key->get<std::string>();
            uint64_t threshold = 0;
            const auto raw = entry.find("threshold");
            if (raw == entry.end() || raw->is_null()) {
                return result::err("Each target needs a threshold.");
            }
            if (!parse_threshold(*raw, threshold, error)) {
                return result::err(std::move(error));
            }

            std::string canonical;
            if (!canonical_claim_target(reader, config.string(), requested, canonical, error)) {
                return result::err(std::move(error));
            }
            // The node pays the neediest target per tick, so a key listed twice
            // only makes which threshold applies ambiguous.
            for (const ClaimTargetEntry& seen : targets) {
                if (seen.public_key == canonical) {
                    return result::err("Duplicate claim target " + canonical + ".");
                }
            }
            targets.push_back(ClaimTargetEntry{std::move(canonical), threshold});
        }
    }

    // Nothing asked for: merging an empty `pow:` would write a null over the
    // whole section.
    if (!has_max_threads && !has_max_tickets && !has_tick && !has_targets) {
        return result::ok(nlohmann::json::object().dump());
    }

    const std::string max_threads_text = !has_max_threads ? std::string()
        : (max_threads_state == FieldState::Null ? "null" : std::to_string(max_threads));
    const std::string extra_yaml = pow_fragment(
        max_threads_text,
        has_max_tickets ? std::to_string(max_tickets) : std::string(),
        has_tick ? std::to_string(tick_seconds) : std::string(),
        has_targets ? &targets : nullptr
    );

    if (!merge_fragment_into_file(config, extra_yaml, error)) {
        return result::err(std::move(error));
    }

    fprintf(stderr, "pow_configure: applied\n%s", extra_yaml.c_str());
    return result::ok();
}


// The accounts a config records, named from the keystore beside it
StdLogosResult LogosBlockchainModule::read_accounts(const std::string& config_path) const {
    if (config_path.empty() && !node) {
        return result::err("No node is running, so there is no config to read; pass its path.");
    }
    const fs::path config = localPathFromFileUrl(config_path.empty() ? node_config_path : config_path);
    if (config.empty()) {
        return result::err("Config path was not specified.");
    }

    UserConfigReader cfg;
    std::string error;
    if (!cfg.load(config, error)) {
        return result::err(std::move(error));
    }

    if (!cfg.isMappingAt("/wallet/known_keys")) {
        return result::err("wallet.known_keys in " + config.string() + " is not a block mapping.");
    }

    const auto lowered = [](std::string v) {
        std::transform(v.begin(), v.end(), v.begin(), [](const unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return v;
    };

    std::map<std::string, std::string> title_by_id;
    nlohmann::json keystore_keys = nlohmann::json::array();
    {
        UserConfigReader keystore;
        std::string ignored;
        if (keystore.load(config.parent_path() / "keystore.yaml", ignored)) {
            for (const auto& [title, key_id] : keystore.entriesAt("/public_keys")) {
                title_by_id[lowered(key_id)] = title;
                keystore_keys.push_back(nlohmann::json{{"key_id", key_id}, {"title", title}});
            }
        }
    }

    // Roles are whatever the config's own fields point at. A key can hold more
    // than one — a generated config funds leader and SDP from the same key — so
    // they are collected rather than resolved to a single label.
    const std::string leader = cfg.scalarAt("/cryptarchia/leader/wallet/funding_pk");
    const std::string sdp = cfg.scalarAt("/sdp/wallet/funding_pk");
    const std::string voucher = cfg.scalarAt("/wallet/voucher_master_key_id");
    const std::string blend = cfg.scalarAt("/blend/non_ephemeral_signing_key_id");

    nlohmann::json accounts = nlohmann::json::array();
    for (const auto& [key_id, public_key] : cfg.entriesAt("/wallet/known_keys")) {
        const std::string id = lowered(key_id);
        nlohmann::json roles = nlohmann::json::array();
        if (!leader.empty() && public_key == lowered(leader))
            roles.push_back("leader_funding");
        if (!sdp.empty() && public_key == lowered(sdp))
            roles.push_back("sdp_funding");
        // The voucher and blend fields name a key *id*, not a public key.
        if (!voucher.empty() && id == lowered(voucher))
            roles.push_back("voucher_master");
        if (!blend.empty() && id == lowered(blend))
            roles.push_back("blend_signing");

        const auto title = title_by_id.find(id);
        accounts.push_back(nlohmann::json{
            {"public_key", public_key},
            {"title", title == title_by_id.end() ? std::string() : title->second},
            {"roles", std::move(roles)},
        });
    }

    nlohmann::json obj;
    obj["accounts"] = std::move(accounts);
    obj["keystore_keys"] = std::move(keystore_keys);
    return result::ok(obj.dump());
}

// The pow section as the config holds it, in the shape pow_configure takes, so
// a caller can show what is set and write the same object back. A generated
// config already carries one auto-claim target, so an empty list here means
// auto-claim is off rather than unconfigured.
StdLogosResult LogosBlockchainModule::read_pow_config(const std::string& config_path) {
    const fs::path config = localPathFromFileUrl(config_path);
    if (config.empty()) {
        return result::err("Config path was not specified.");
    }

    UserConfigReader cfg;
    std::string error;
    if (!cfg.load(config, error)) {
        return result::err(std::move(error));
    }

    nlohmann::json obj;
    const std::string max_threads = cfg.scalarAt("/pow/mining/max_threads");
    if (max_threads.empty() || max_threads == "null") {
        obj["max_threads"] = nullptr;
    } else {
        obj["max_threads"] = max_threads;
    }
    obj["max_tickets_per_block"] = cfg.scalarAt("/pow/mining/max_tickets_per_block");
    obj["tick_seconds"] = cfg.scalarAt("/pow/auto_claim/tick/value");

    nlohmann::json targets = nlohmann::json::array();
    for (size_t i = 0;; ++i) {
        const std::string base = "/pow/auto_claim/targets/" + std::to_string(i);
        const std::string public_key = cfg.scalarAt((base + "/public_key").c_str());
        if (public_key.empty())
            break;
        targets.push_back(nlohmann::json{
            {"public_key", public_key},
            {"threshold", cfg.scalarAt((base + "/threshold").c_str())},
        });
    }
    obj["auto_claim_targets"] = std::move(targets);
    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::get_peer_id(const std::string& config_path) {
    const std::string config = localPathFromFileUrl(config_path);

    restrict_keystore(config);
    auto [value, error] = ::get_peer_id(config.c_str());
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    const std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free peer id string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(out);
}

StdLogosResult LogosBlockchainModule::get_deployment_info(
    const std::string& config_path,
    const std::string& deployment
) {
    const std::string config = localPathFromFileUrl(config_path);
    const std::string deployment_path = localPathFromFileUrl(deployment);
    const char* deployment_ptr = deployment_path.empty() ? nullptr : deployment_path.c_str();

    restrict_keystore(config);
    auto [value, error] = ::get_deployment_info(config.c_str(), deployment_ptr);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["chain_id"] = value->chain_id;
    obj["genesis_time"] = value->genesis_time;
    obj["node_version"] = value->node_version;
    obj["protocol_names"] = {
        {"blend", value->protocol_names.blend},
        {"cryptarchia", value->protocol_names.cryptarchia},
        {"kademlia", value->protocol_names.kademlia},
        {"identify", value->protocol_names.identify},
        {"chain_sync", value->protocol_names.chain_sync},
        {"mempool", value->protocol_names.mempool},
    };

    OperationStatus free_status = free_deployment_info(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free deployment info: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

// Wallet

StdLogosResult LogosBlockchainModule::wallet_get_balance(
    const std::string& address_hex,
    const std::optional<std::string>& optional_tip_hex
) const {
    fprintf(stderr, "wallet_get_balance: address_hex=%s\n", address_hex.c_str());
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> bytes = parse_address_hex(address_hex);
    if (bytes.empty() || static_cast<int>(bytes.size()) != ADDRESS_BYTES) {
        return result::err("Address must be 64 hex characters (32 bytes).");
    }

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (optional_tip_hex && !optional_tip_hex->empty()) {
        tip_bytes = parse_address_hex(*optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    auto [value, error] = get_balance(node, bytes.data(), optional_tip);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    return result::ok(std::to_string(value));
}

StdLogosResult LogosBlockchainModule::wallet_transfer_funds(
    const std::string& change_public_key,
    const std::vector<std::string>& sender_addresses,
    const std::string& recipient_address,
    const std::string& amount,
    const std::string& optional_tip_hex
) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    std::string amount_trimmed = amount;
    boost::algorithm::trim(amount_trimmed);
    uint64_t amount_val = 0;
    auto [ptr, ec] = std::from_chars(amount_trimmed.data(), amount_trimmed.data() + amount_trimmed.size(), amount_val);
    if (ec != std::errc{} || ptr != amount_trimmed.data() + amount_trimmed.size() || amount_trimmed.empty()) {
        return result::err("Invalid amount (positive integer required).");
    }

    const std::vector<uint8_t> change_bytes = parse_address_hex(change_public_key);
    if (change_bytes.empty() || static_cast<int>(change_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid change_public_key (64 hex characters required).");
    }
    const std::vector<uint8_t> recipient_bytes = parse_address_hex(recipient_address);
    if (recipient_bytes.empty() || static_cast<int>(recipient_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid recipient_address (64 hex characters required).");
    }
    if (sender_addresses.empty()) {
        return result::err("At least one sender address is required.");
    }
    std::vector<std::vector<uint8_t>> funding_bytes;
    for (const std::string& hex : sender_addresses) {
        std::vector<uint8_t> b = parse_address_hex(hex);
        if (b.empty() || static_cast<int>(b.size()) != ADDRESS_BYTES) {
            return result::err("Invalid sender address (64 hex characters required).");
        }
        funding_bytes.push_back(std::move(b));
    }
    std::vector<const uint8_t*> funding_ptrs;
    for (const auto& b : funding_bytes)
        funding_ptrs.push_back(b.data());

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (!optional_tip_hex.empty()) {
        tip_bytes = parse_address_hex(optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    TransferFundsArguments args{};
    args.optional_tip = optional_tip;
    args.change_public_key = change_bytes.data();
    args.funding_public_keys = funding_ptrs.data();
    args.funding_public_keys_len = funding_ptrs.size();
    args.recipient_public_key = recipient_bytes.data();
    args.amount = amount_val;

    auto [value, error] = transfer_funds(node, &args);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }
    return result::ok(bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), ADDRESS_BYTES));
}

StdLogosResult LogosBlockchainModule::wallet_get_known_addresses() const {
    if (!node) {
        fprintf(stderr, "Could not execute the operation: The node is not running.\n");
        return result::err("The node is not running.");
    }
    auto [value, error] = get_known_addresses(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < value.len; ++i) {
        // ReSharper disable once CppTooWideScope
        const uint8_t* ptr = value.addresses[i];
        if (ptr) {
            out.push_back(bytes_to_hex(ptr, ADDRESS_BYTES));
        }
    }
    OperationStatus free_status = free_known_addresses(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free known addresses: %s\n", operation_status::take_message(free_status).c_str());
    }
    fprintf(
        stderr,
        "blockchain lib: known addresses, count=%zu sample:%s\n",
        out.size(),
        out.empty() ? "(none)" : out.front().c_str()
    );
    return result::ok(std::move(out));
}

StdLogosResult LogosBlockchainModule::wallet_get_notes(
    const std::string& wallet_address_hex,
    const std::string& optional_tip_hex
) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> address_bytes = parse_address_hex(wallet_address_hex);
    if (address_bytes.empty() || static_cast<int>(address_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid wallet address (64 hex characters required).");
    }

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (!optional_tip_hex.empty()) {
        tip_bytes = parse_address_hex(optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    auto [value, error] = get_wallet_notes(node, address_bytes.data(), optional_tip);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["tip"] = bytes_to_hex(value.tip, TX_HASH_BYTES);
    json notes = json::array();
    for (size_t i = 0; i < value.len; ++i) {
        const auto& [note_id, note_value] = value.notes[i];
        json n;
        n["id"] = bytes_to_hex(note_id, TX_HASH_BYTES);
        // Value is u64; serialized as a string to avoid JSON number precision loss.
        n["value"] = std::to_string(note_value);
        notes.push_back(std::move(n));
    }
    obj["notes"] = std::move(notes);

    OperationStatus free_status = free_wallet_notes(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free wallet notes: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::wallet_get_leader_aged_notes(const std::string& optional_tip_hex) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (!optional_tip_hex.empty()) {
        tip_bytes = parse_address_hex(optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    auto [value, error] = get_leader_aged_notes(node, optional_tip);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["tip"] = bytes_to_hex(value.tip, TX_HASH_BYTES);
    json notes = json::array();
    for (size_t i = 0; i < value.len; ++i) {
        const auto& [note_id, note_value, public_key] = value.notes[i];
        json n;
        n["id"] = bytes_to_hex(note_id, TX_HASH_BYTES);
        // Value is u64; serialized as a string to avoid JSON number precision loss.
        n["value"] = std::to_string(note_value);
        n["public_key"] = bytes_to_hex(public_key, ADDRESS_BYTES);
        notes.push_back(std::move(n));
    }
    obj["notes"] = std::move(notes);
    obj["total_value"] = std::to_string(value.total_value);

    OperationStatus free_status = free_leader_aged_notes(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free leader aged notes: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::leader_claim() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::leader_claim(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    return result::ok(bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), TX_HASH_BYTES));
}

// Channel

StdLogosResult LogosBlockchainModule::channel_deposit(
    const std::string& channel_id_hex,
    const std::string& funding_public_key_hex,
    const std::string& amount,
    const std::string& metadata_hex,
    const std::string& optional_tip_hex
) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    std::string amount_trimmed = amount;
    boost::algorithm::trim(amount_trimmed);
    uint64_t amount_val = 0;
    auto [ptr, ec] = std::from_chars(amount_trimmed.data(), amount_trimmed.data() + amount_trimmed.size(), amount_val);
    if (ec != std::errc{} || ptr != amount_trimmed.data() + amount_trimmed.size() || amount_trimmed.empty()) {
        return result::err("Invalid amount (positive integer required).");
    }
    if (amount_val == 0) {
        return result::err("Invalid amount (must be greater than zero).");
    }

    const std::vector<uint8_t> channel_bytes = parse_address_hex(channel_id_hex);
    if (channel_bytes.empty() || static_cast<int>(channel_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid channel_id (64 hex characters required).");
    }

    const std::vector<uint8_t> funding_bytes = parse_address_hex(funding_public_key_hex);
    if (funding_bytes.empty() || static_cast<int>(funding_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid funding_public_key (64 hex characters required).");
    }

    std::vector<uint8_t> metadata_bytes;
    if (!metadata_hex.empty() && !parse_hex_bytes(metadata_hex, metadata_bytes)) {
        return result::err("Invalid metadata (even-length hex string required).");
    }

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (!optional_tip_hex.empty()) {
        tip_bytes = parse_address_hex(optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    ChannelDepositArguments args{};
    args.optional_tip = optional_tip;
    args.channel_id = channel_bytes.data();
    args.funding_public_key = funding_bytes.data();
    args.amount = amount_val;
    args.metadata = metadata_bytes.empty() ? nullptr : metadata_bytes.data();
    args.metadata_len = metadata_bytes.size();

    auto [value, error] = ::channel_deposit(node, &args);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }
    return result::ok(bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), ADDRESS_BYTES));
}

StdLogosResult LogosBlockchainModule::channel_deposit_with_notes(
    const std::string& channel_id_hex,
    const std::vector<std::string>& input_note_id_hexes,
    const std::string& metadata_hex,
    const std::string& change_public_key_hex,
    const std::vector<std::string>& funding_public_key_hexes,
    const std::string& max_tx_fee,
    const std::string& optional_tip_hex
) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> channel_bytes = parse_address_hex(channel_id_hex);
    if (channel_bytes.empty() || static_cast<int>(channel_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid channel_id (64 hex characters required).");
    }

    if (input_note_id_hexes.empty()) {
        return result::err("At least one input note is required.");
    }
    // Note IDs are 32-byte values stored contiguously so the buffer can be passed
    // as a `NoteId` (uint8_t[32]) array.
    std::vector<uint8_t> note_ids_flat;
    note_ids_flat.reserve(input_note_id_hexes.size() * ADDRESS_BYTES);
    for (const std::string& hex : input_note_id_hexes) {
        const std::vector<uint8_t> b = parse_address_hex(hex);
        if (b.empty() || static_cast<int>(b.size()) != ADDRESS_BYTES) {
            return result::err("Invalid input note id (64 hex characters required).");
        }
        note_ids_flat.insert(note_ids_flat.end(), b.begin(), b.end());
    }

    const std::vector<uint8_t> change_bytes = parse_address_hex(change_public_key_hex);
    if (change_bytes.empty() || static_cast<int>(change_bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid change_public_key (64 hex characters required).");
    }

    if (funding_public_key_hexes.empty()) {
        return result::err("At least one funding public key is required.");
    }
    std::vector<std::vector<uint8_t>> funding_bytes;
    for (const std::string& hex : funding_public_key_hexes) {
        std::vector<uint8_t> b = parse_address_hex(hex);
        if (b.empty() || static_cast<int>(b.size()) != ADDRESS_BYTES) {
            return result::err("Invalid funding public key (64 hex characters required).");
        }
        funding_bytes.push_back(std::move(b));
    }
    std::vector<const uint8_t*> funding_ptrs;
    funding_ptrs.reserve(funding_bytes.size());
    for (const auto& b : funding_bytes)
        funding_ptrs.push_back(b.data());

    std::string fee_trimmed = max_tx_fee;
    boost::algorithm::trim(fee_trimmed);
    uint64_t max_tx_fee_val = 0;
    auto [ptr, ec] = std::from_chars(fee_trimmed.data(), fee_trimmed.data() + fee_trimmed.size(), max_tx_fee_val);
    if (ec != std::errc{} || ptr != fee_trimmed.data() + fee_trimmed.size() || fee_trimmed.empty()) {
        return result::err("Invalid max_tx_fee (non-negative integer required).");
    }

    std::vector<uint8_t> metadata_bytes;
    if (!metadata_hex.empty() && !parse_hex_bytes(metadata_hex, metadata_bytes)) {
        return result::err("Invalid metadata (even-length hex string required).");
    }

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (!optional_tip_hex.empty()) {
        tip_bytes = parse_address_hex(optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    ChannelDepositWithNotesArguments args{};
    args.optional_tip = optional_tip;
    args.channel_id = channel_bytes.data();
    args.input_note_ids = reinterpret_cast<const NoteId*>(note_ids_flat.data());
    args.input_note_ids_len = input_note_id_hexes.size();
    args.metadata = metadata_bytes.empty() ? nullptr : metadata_bytes.data();
    args.metadata_len = metadata_bytes.size();
    args.change_public_key = change_bytes.data();
    args.funding_public_keys = funding_ptrs.data();
    args.funding_public_keys_len = funding_ptrs.size();
    args.max_tx_fee = max_tx_fee_val;

    auto [value, error] = ::channel_deposit_with_notes(node, &args);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }
    return result::ok(bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), ADDRESS_BYTES));
}

StdLogosResult LogosBlockchainModule::get_channel_state(const std::string& channel_id_hex) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> bytes = parse_address_hex(channel_id_hex);
    if (bytes.empty() || static_cast<int>(bytes.size()) != ADDRESS_BYTES) {
        return result::err("Invalid channel_id (64 hex characters required).");
    }

    auto [value, error] = ::get_channel_state(node, bytes.data());
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(
            stderr, "Failed to free channel state string: %s\n", operation_status::take_message(free_status).c_str()
        );
    }
    return result::ok(std::move(out));
}

StdLogosResult LogosBlockchainModule::wallet_get_claimable_vouchers(
    const std::optional<std::string>& optional_tip_hex
) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    std::vector<uint8_t> tip_bytes;
    const HeaderId* optional_tip = nullptr;
    if (optional_tip_hex && !optional_tip_hex->empty()) {
        tip_bytes = parse_address_hex(*optional_tip_hex);
        if (tip_bytes.empty() || static_cast<int>(tip_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional tip (64 hex characters or empty).");
        }
        optional_tip = reinterpret_cast<const HeaderId*>(tip_bytes.data());
    }

    auto [value, error] = get_claimable_vouchers(node, optional_tip);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["tip"] = bytes_to_hex(reinterpret_cast<const uint8_t*>(&value.tip), ADDRESS_BYTES);
    obj["vouchers"] = json::array();

    for (size_t i = 0; i < value.len; ++i) {
        const auto& [commitment, nullifier] = value.vouchers[i];
        obj["vouchers"].push_back({
            {"commitment", bytes_to_hex(reinterpret_cast<const uint8_t*>(&commitment), ADDRESS_BYTES)},
            {"nullifier", bytes_to_hex(reinterpret_cast<const uint8_t*>(&nullifier), ADDRESS_BYTES)},
        });
    }

    // Value is u64; serialized as a string to avoid JSON number precision loss.
    obj["reward_amount"] = std::to_string(value.reward_amount);
    obj["total_claimable"] = std::to_string(value.total_claimable);

    OperationStatus free_status = free_claimable_vouchers(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free claimable vouchers: %s\n", operation_status::take_message(free_status).c_str());
    }

    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::wallet_fund_tx(const std::string& request_json) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::wallet_fund_tx(node, request_json.c_str());
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free funded tx string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

// Transactions

StdLogosResult LogosBlockchainModule::submit_signed_transaction(const std::string& signed_tx_json) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::submit_signed_transaction(node, signed_tx_json.c_str());
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }
    return result::ok(bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), TX_HASH_BYTES));
}

// Blend

StdLogosResult LogosBlockchainModule::blend_join_as_core_node(
    const std::string& locator,
    const std::string& optional_service_note_id_hex
) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    if (locator.empty()) {
        return result::err("Invalid locator (must not be empty).");
    }

    std::vector<uint8_t> service_note_id_bytes;
    if (!optional_service_note_id_hex.empty()) {
        service_note_id_bytes = parse_address_hex(optional_service_note_id_hex);
        if (static_cast<int>(service_note_id_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid optional_service_note_id_hex (64 hex characters required, or empty to let the node pick).");
        }
    }
    const uint8_t* service_note_id = service_note_id_bytes.empty() ? nullptr : service_note_id_bytes.data();

    auto [value, error] = ::blend_join_as_core_node(node, locator.c_str(), service_note_id);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string declaration_id = bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), sizeof(value));
    fprintf(stderr, "Successfully joined as a core node. DeclarationId: %s\n", declaration_id.c_str());
    return result::ok(std::move(declaration_id));
}

StdLogosResult LogosBlockchainModule::blend_info() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::blend_info(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free blend info string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

StdLogosResult LogosBlockchainModule::blend_requirements() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::blend_requirements(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    return result::ok(blend_requirements_to_json(value).dump());
}

StdLogosResult LogosBlockchainModule::blend_withdraw() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::blend_withdraw(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    return result::ok(blend_withdrawal_to_json(value).dump());
}

StdLogosResult LogosBlockchainModule::blend_rewards() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::blend_rewards(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    return result::ok(blend_rewards_to_json(value).dump());
}

StdLogosResult LogosBlockchainModule::blend_status() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::blend_status(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    const json obj = blend_status_to_json(value);
    OperationStatus free_status = free_blend_status(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free Blend status: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

// Chain

StdLogosResult LogosBlockchainModule::get_chain_id() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::get_chain_id(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free chain ID string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

StdLogosResult LogosBlockchainModule::get_fork_digest() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::get_fork_digest(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free fork digest string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

// Metrics

std::string LogosBlockchainModule::collectOpenMetricsText() const {
    if (!node) {
        fprintf(stderr, "Failed to collect OpenMetrics: the node is not running.\n");
        return {};
    }

    auto [value, error] = ::get_open_metrics(node);
    if (!is_ok(&error)) {
        fprintf(stderr, "Failed to collect OpenMetrics: %s\n", operation_status::take_message(error).c_str());
        return {};
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free OpenMetrics document: %s\n", operation_status::take_message(free_status).c_str());
    }
    return out;
}

// Version

StdLogosResult LogosBlockchainModule::get_build_version_info() {
    auto [value, error] = ::get_build_version_info();
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free build version info: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

// Network

StdLogosResult LogosBlockchainModule::get_network_info() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::get_network_info(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["n_peers"] = static_cast<int64_t>(value.n_peers);
    obj["n_connections"] = value.n_connections;
    obj["n_pending_connections"] = value.n_pending_connections;
    obj["n_discovered_peers"] = static_cast<int64_t>(value.n_discovered_peers);
    return result::ok(obj.dump());
}

// Explorer

StdLogosResult LogosBlockchainModule::get_block(const std::string& header_id_hex) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> bytes = parse_address_hex(header_id_hex);
    if (bytes.empty() || static_cast<int>(bytes.size()) != ADDRESS_BYTES) {
        return result::err("Header ID must be 64 hex characters (32 bytes).");
    }

    auto [value, error] = ::get_block(node, reinterpret_cast<const HeaderId*>(bytes.data()));
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free block string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

StdLogosResult LogosBlockchainModule::get_blocks(const uint64_t from_slot, const uint64_t to_slot) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::get_blocks(node, from_slot, to_slot);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free blocks string: %s\n", operation_status::take_message(free_status).c_str());
    }

    json blocks;
    try {
        blocks = json::parse(out);
    } catch (const json::parse_error&) {
        return result::ok(std::move(out));
    }
    if (!blocks.is_array()) {
        return result::ok(std::move(out));
    }

    bool normalized = false;
    for (json& block : blocks) {
        normalized = normalize_block_transaction_hashes(block) || normalized;
    }
    if (normalized) {
        return result::ok(blocks.dump());
    }
    return result::ok(std::move(out));
}

StdLogosResult LogosBlockchainModule::get_transaction(const std::string& tx_hash_hex) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> bytes = parse_address_hex(tx_hash_hex);
    if (bytes.empty() || static_cast<int>(bytes.size()) != ADDRESS_BYTES) {
        return result::err("Transaction hash must be 64 hex characters (32 bytes).");
    }

    auto [value, error] = ::get_transaction(node, reinterpret_cast<const TxHash*>(bytes.data()));
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free transaction string: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(std::move(out));
}

// Cryptarchia

StdLogosResult LogosBlockchainModule::get_cryptarchia_info() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::get_cryptarchia_info(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["lib"] = bytes_to_hex(reinterpret_cast<const uint8_t*>(value->lib), ADDRESS_BYTES);
    obj["lib_slot"] = static_cast<int64_t>(value->lib_slot);
    obj["tip"] = bytes_to_hex(reinterpret_cast<const uint8_t*>(value->tip), ADDRESS_BYTES);
    obj["slot"] = static_cast<int64_t>(value->slot);
    obj["height"] = static_cast<int64_t>(value->height);
    switch (value->mode) {
    case State::Online:
        obj["mode"] = "Online";
        break;
    case State::NotStarted:
        obj["mode"] = "NotStarted";
        break;
    default:
        obj["mode"] = "Bootstrapping";
        break;
    }

    OperationStatus free_status = free_cryptarchia_info(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free cryptarchia info: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::get_block_events(const std::string& header_id_hex) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    const std::vector<uint8_t> bytes = parse_address_hex(header_id_hex);
    if (bytes.empty() || static_cast<int>(bytes.size()) != ADDRESS_BYTES) {
        return result::err("Header ID must be 64 hex characters (32 bytes).");
    }

    auto [value, error] = ::get_block_events(node, reinterpret_cast<const HeaderId*>(bytes.data()));
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::string out(value);
    OperationStatus free_status = free_cstring(value);
    if (!is_ok(&free_status)) {
        fprintf(
            stderr, "Failed to free block events string: %s\n", operation_status::take_message(free_status).c_str()
        );
    }
    return result::ok(std::move(out));
}

// Time

StdLogosResult LogosBlockchainModule::get_time_info() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::get_time_info(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    std::time_t genesis = static_cast<std::time_t>(value->genesis_time_unix);
    std::tm genesis_tm{};
    gmtime_r(&genesis, &genesis_tm);
    char genesis_time[sizeof "YYYY-MM-DDTHH:MM:SSZ"];
    std::strftime(genesis_time, sizeof genesis_time, "%Y-%m-%dT%H:%M:%SZ", &genesis_tm);

    json era_timings = json::object();
    for (size_t i = 0; i < value->era_timings_len; ++i) {
        const EraTiming& era = value->era_timings[i];
        era_timings[std::to_string(era.first_epoch)] = {
            {"slot_duration_ms", static_cast<int64_t>(era.slot_duration_ms)},
            {"slots_per_epoch", static_cast<int64_t>(era.slots_per_epoch)},
        };
    }

    json obj;
    obj["genesis_time"] = genesis_time;
    obj["current_slot"] = static_cast<int64_t>(value->current_slot);
    obj["current_epoch"] = value->current_epoch;
    obj["era_timings"] = std::move(era_timings);

    OperationStatus free_status = free_time_info(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free time info: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

// PoW

StdLogosResult LogosBlockchainModule::pow_start_mining() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    OperationStatus status = ::pow_start_mining(node);
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::pow_stop_mining() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    OperationStatus status = ::pow_stop_mining(node);
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::pow_start_auto_claim() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    OperationStatus status = ::pow_start_auto_claim(node);
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::pow_stop_auto_claim() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    OperationStatus status = ::pow_stop_auto_claim(node);
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::pow_claim(const std::string& claim_address_hex) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    // A null claim address pays out to whichever auto-claim target is furthest below its threshold.
    std::vector<uint8_t> claim_address_bytes;
    const uint8_t* claim_address = nullptr;
    if (!claim_address_hex.empty()) {
        claim_address_bytes = parse_address_hex(claim_address_hex);
        if (static_cast<int>(claim_address_bytes.size()) != ADDRESS_BYTES) {
            return result::err("Invalid claim address (64 hex characters or empty).");
        }
        claim_address = claim_address_bytes.data();
    }

    auto [value, error] = ::pow_claim(node, claim_address);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    return result::ok(bytes_to_hex(reinterpret_cast<const uint8_t*>(&value), TX_HASH_BYTES));
}

StdLogosResult LogosBlockchainModule::pow_claimable_rewards() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::pow_claimable_rewards(node);
    if (!is_ok(&error)) {
        return result::err(operation_status::take_message(error));
    }

    json obj;
    obj["claimable_tickets"] = static_cast<int64_t>(value.claimable_tickets);
    obj["slots_until_expiry"] = json::array();
    for (size_t i = 0; i < value.len; ++i) {
        obj["slots_until_expiry"].push_back(static_cast<int64_t>(value.slots_until_expiry[i]));
    }

    OperationStatus free_status = free_pow_claimable_rewards(value);
    if (!is_ok(&free_status)) {
        fprintf(
            stderr, "Failed to free PoW claimable rewards: %s\n", operation_status::take_message(free_status).c_str()
        );
    }
    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::pow_status() const {
    if (!node) {
        return result::err("The node is not running.");
    }

    auto [value, error] = ::pow_status(node);
    if (!is_ok(&error)) {
        // Freeing a failed result is a no-op, so this only matters if the FFI ever
        // starts handing back a target list alongside an error.
        static_cast<void>(free_pow_status(value));
        return result::err(operation_status::take_message(error));
    }

    json auto_claim;
    auto_claim["is_armed"] = value.auto_claim.is_armed;
    auto_claim["tick"] = {
        {"unit", value.auto_claim.tick_unit == Slots ? "slots" : "seconds"},
        {"value", static_cast<uint64_t>(value.auto_claim.tick)},
    };
    auto_claim["targets"] = json::array();
    for (size_t i = 0; i < value.auto_claim.targets_len; ++i) {
        const PoWClaimTargetStatus& target = value.auto_claim.targets[i];
        json t;
        t["public_key"] = bytes_to_hex(target.public_key, ADDRESS_BYTES);
        // Value is u64; serialized as a string to avoid JSON number precision loss.
        t["threshold"] = std::to_string(target.threshold);
        // A missing balance means the node couldn't read the wallet.
        t["balance"] = target.balance.is_some ? json(std::to_string(target.balance.value)) : json(nullptr);
        auto_claim["targets"].push_back(std::move(t));
    }

    json obj;
    obj["is_mining"] = value.is_mining;
    obj["are_rewards_enabled"] = value.are_rewards_enabled;
    obj["auto_claim"] = std::move(auto_claim);

    OperationStatus free_status = free_pow_status(value);
    if (!is_ok(&free_status)) {
        fprintf(stderr, "Failed to free PoW status: %s\n", operation_status::take_message(free_status).c_str());
    }
    return result::ok(obj.dump());
}

StdLogosResult LogosBlockchainModule::pow_set_mining_settings(const std::string& settings_json) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    OperationStatus status = ::pow_set_mining_settings(node, settings_json.c_str());
    return result::from_operation_status(status);
}

StdLogosResult LogosBlockchainModule::pow_set_auto_claim_settings(const std::string& settings_json) const {
    if (!node) {
        return result::err("The node is not running.");
    }

    OperationStatus status = ::pow_set_auto_claim_settings(node, settings_json.c_str());
    return result::from_operation_status(status);
}
