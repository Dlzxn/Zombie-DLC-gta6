#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace zm {

inline constexpr uint32_t kSaveFormatVersion = 1;
inline constexpr int kMinSlot = 1;
inline constexpr int kMaxSlot = 2;

enum class HeroId {
    Jason = 0,
    Lucia = 1,
};

struct SavedWeapon {
    uint32_t weapon_hash = 0;
    uint32_t ammo_hash = 0;
    int32_t ammo = 0;
};

struct CharacterSnapshot {
    float health = 100.0f;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    float heading = 0.0f;
    bool in_interior = true;
    float infection_pct = 0.0f; // Hero green bite meter (0..100)
    uint32_t equipped_weapon = 0; // Active weapon JOAAT32 hash (0 = unarmed/default)
    std::vector<SavedWeapon> weapons; // Owned weapons + ammo counts (backward-compatible)
};

struct WorldSaveData {
    std::string world_id;
    uint32_t format_version = kSaveFormatVersion;
    std::string saved_at_utc;
    int32_t game_time_minutes = 480; // 08:00 default
    HeroId active_hero = HeroId::Jason;
    CharacterSnapshot jason;
    CharacterSnapshot lucia;
    std::string district = "Key Lento";
    bool saved_from_vehicle = false;
    int32_t medkits = 2; // Starter survival medkits (1 medkit fully zeroes bite meter)
    int32_t fuel_cans = 1; // REVIEW-01 P1-10: Persist fuel cans across reloads
    int32_t survival_day = 1; // REVIEW-01 P1-10: Persist survival day counter
    std::string inventory_blob; // v0.2.0 backward-compatible serialized containers, bags & items
    std::string safehouse_kv; // TASK-01 backward-compatible Jason's House fortification state
};

enum class SaveError {
    Ok = 0,
    InvalidProfileId,
    InvalidSlot,
    EmptySlot,
    CorruptedPrimaryBackupAvailable,
    BothCorrupted,
    NewerFormatVersion,
    IoFailure,
    VerificationFailed,
    WorldIdMismatch,
};

struct SlotInspection {
    int slot = 0;
    SaveError status = SaveError::EmptySlot;
    std::optional<WorldSaveData> summary;
    bool has_backup = false;
    std::string detail;
    std::string ui_label_ru;
};

struct LoadResult {
    SaveError status = SaveError::EmptySlot;
    std::optional<WorldSaveData> data;
    bool recovered_from_backup = false;
    std::string detail;
};

class SaveEngine {
public:
    // base_dir is typically %LOCALAPPDATA%\ZombieMode\Saves
    explicit SaveEngine(std::filesystem::path base_dir);

    static bool is_valid_profile_id(const std::string& profile_id);
    static bool is_valid_slot(int slot);
    static std::string current_utc_iso();
    static std::string generate_world_id(const std::string& profile_id, int slot);
    static uint32_t compute_crc32(const std::string& bytes);
    static std::string slot_status_label_ru(SaveError status);

    std::filesystem::path profile_dir(const std::string& profile_id) const;
    std::filesystem::path slot_dir(const std::string& profile_id, int slot) const;

    // Atomically write, flush, verify, rotate previous good backup (same world_id only),
    // and update last_good_slot. When replace_world_clear_old_backup=true (confirmed New Game),
    // clears any stale backup from the replaced world AFTER new primary is atomically committed.
    SaveError save_slot(
        const std::string& profile_id,
        int slot,
        const WorldSaveData& data,
        std::string* detail_out = nullptr,
        bool replace_world_clear_old_backup = false) const;

    // Inspect a single slot without mutating files.
    SlotInspection inspect_slot(const std::string& profile_id, int slot) const;

    // Inspect slots 1 and 2 for a specific profile only (never scans other profiles).
    std::vector<SlotInspection> list_slots(const std::string& profile_id) const;

    // Load a slot. If primary is corrupted and allow_backup_recovery is false, returns CorruptedPrimaryBackupAvailable.
    LoadResult load_slot(const std::string& profile_id, int slot, bool allow_backup_recovery = false) const;

    // Load a slot strictly verifying expected_world_id (used on death reload and bound-load verification).
    LoadResult load_world_snapshot(
        const std::string& profile_id,
        int slot,
        const std::string& expected_world_id,
        bool allow_backup_recovery = false) const;

    // Return last successfully saved slot (1 or 2) for THIS profile only, or nullopt if none valid.
    std::optional<int> get_last_good_slot(const std::string& profile_id) const;

    // Load the last good save for THIS profile only.
    LoadResult load_continue(const std::string& profile_id, bool allow_backup_recovery = false) const;

    static std::string serialize_record(const WorldSaveData& data);
    static SaveError deserialize_record(const std::string& raw, WorldSaveData& out, std::string* detail_out = nullptr);

private:
    std::filesystem::path base_dir_;

    SaveError write_file_flushed(const std::filesystem::path& path, const std::string& content) const;
    SaveError update_last_good_slot(const std::string& profile_id, int slot) const;
};

} // namespace zm
