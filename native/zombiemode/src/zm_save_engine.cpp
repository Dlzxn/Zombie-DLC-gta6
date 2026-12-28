#include "zm_save_engine.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace zm {

namespace {

std::atomic<uint64_t> g_world_seq{1};

std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string sanitize_single_line(std::string s) {
    for (char& c : s) {
        if (c == '\r' || c == '\n') {
            c = ' ';
        }
    }
    return s;
}

bool read_entire_file(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        return false;
    }
    out = ss.str();
    return true;
}

bool atomic_replace_file(const std::filesystem::path& src_tmp, const std::filesystem::path& dst) {
    return MoveFileExW(
               src_tmp.c_str(),
               dst.c_str(),
               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace

SaveEngine::SaveEngine(std::filesystem::path base_dir)
    : base_dir_(std::move(base_dir)) {}

bool SaveEngine::is_valid_profile_id(const std::string& profile_id) {
    if (profile_id.empty() || profile_id.size() > 64) {
        return false;
    }
    const std::string low = to_lower_ascii(profile_id);
    if (low == "default" || low == "unknown" || low == "shared" || low == "none" || low == "0000000000000000") {
        return false;
    }
    if (profile_id.find("..") != std::string::npos) {
        return false;
    }
    for (unsigned char c : profile_id) {
        const bool ok = std::isalnum(c) || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool SaveEngine::is_valid_slot(int slot) {
    return slot >= kMinSlot && slot <= kMaxSlot;
}

std::string SaveEngine::current_utc_iso() {
    std::time_t now = std::time(nullptr);
    std::tm utc_tm{};
    gmtime_s(&utc_tm, &now);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc_tm);
    return std::string(buf);
}

std::string SaveEngine::generate_world_id(const std::string& profile_id, int slot) {
    const uint64_t seq = g_world_seq.fetch_add(1, std::memory_order_relaxed);
    const uint64_t ticks = GetTickCount64();
    std::ostringstream ss;
    ss << "zm-" << profile_id << "-s" << slot << "-" << std::hex << ticks << "-" << seq;
    return ss.str();
}

std::string SaveEngine::slot_status_label_ru(SaveError status) {
    switch (status) {
        case SaveError::EmptySlot:
            return "Свободно";
        case SaveError::Ok:
            return "Занято";
        case SaveError::CorruptedPrimaryBackupAvailable:
            return "Нужна резервная копия";
        case SaveError::NewerFormatVersion:
            return "Требуется обновление";
        case SaveError::BothCorrupted:
        case SaveError::IoFailure:
        case SaveError::VerificationFailed:
        case SaveError::WorldIdMismatch:
        default:
            return "Не удалось прочитать";
    }
}

uint32_t SaveEngine::compute_crc32(const std::string& bytes) {
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char b : bytes) {
        crc ^= static_cast<uint32_t>(b);
        for (int i = 0; i < 8; ++i) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

std::filesystem::path SaveEngine::profile_dir(const std::string& profile_id) const {
    return base_dir_ / profile_id;
}

std::filesystem::path SaveEngine::slot_dir(const std::string& profile_id, int slot) const {
    return profile_dir(profile_id) / ("slot" + std::to_string(slot));
}

std::string SaveEngine::serialize_record(const WorldSaveData& data) {
    std::ostringstream body;
    body << std::fixed << std::setprecision(4);
    body << "magic=ZMSV\n";
    body << "format_version=" << data.format_version << "\n";
    body << "world_id=" << sanitize_single_line(data.world_id) << "\n";
    body << "saved_at_utc=" << sanitize_single_line(data.saved_at_utc.empty() ? current_utc_iso() : data.saved_at_utc) << "\n";
    body << "game_time_minutes=" << data.game_time_minutes << "\n";
    body << "active_hero=" << (data.active_hero == HeroId::Lucia ? "lucia" : "jason") << "\n";
    body << "district=" << sanitize_single_line(data.district) << "\n";
    body << "saved_from_vehicle=" << (data.saved_from_vehicle ? "1" : "0") << "\n";

    auto format_weapons = [](const std::vector<SavedWeapon>& ws) -> std::string {
        std::string out;
        char entry[48]{};
        for (size_t i = 0; i < ws.size(); ++i) {
            if (ws[i].weapon_hash == 0) continue;
            if (!out.empty()) out.push_back(',');
            std::snprintf(entry, sizeof(entry), "%08X:%08X:%d",
                          ws[i].weapon_hash, ws[i].ammo_hash, std::max(0, ws[i].ammo));
            out += entry;
        }
        return out;
    };
    auto format_hex32 = [](uint32_t v) -> std::string {
        char buf[16]{};
        std::snprintf(buf, sizeof(buf), "%08X", v);
        return buf;
    };

    body << "jason_health=" << data.jason.health << "\n";
    body << "jason_x=" << data.jason.x << "\n";
    body << "jason_y=" << data.jason.y << "\n";
    body << "jason_z=" << data.jason.z << "\n";
    body << "jason_heading=" << data.jason.heading << "\n";
    body << "jason_in_interior=" << (data.jason.in_interior ? "1" : "0") << "\n";
    body << "jason_infection_pct=" << data.jason.infection_pct << "\n";
    if (data.jason.equipped_weapon != 0) {
        body << "jason_equipped_weapon=" << format_hex32(data.jason.equipped_weapon) << "\n";
    }
    if (!data.jason.weapons.empty()) {
        body << "jason_weapons=" << format_weapons(data.jason.weapons) << "\n";
    }

    body << "lucia_health=" << data.lucia.health << "\n";
    body << "lucia_x=" << data.lucia.x << "\n";
    body << "lucia_y=" << data.lucia.y << "\n";
    body << "lucia_z=" << data.lucia.z << "\n";
    body << "lucia_heading=" << data.lucia.heading << "\n";
    body << "lucia_in_interior=" << (data.lucia.in_interior ? "1" : "0") << "\n";
    body << "lucia_infection_pct=" << data.lucia.infection_pct << "\n";
    if (data.lucia.equipped_weapon != 0) {
        body << "lucia_equipped_weapon=" << format_hex32(data.lucia.equipped_weapon) << "\n";
    }
    if (!data.lucia.weapons.empty()) {
        body << "lucia_weapons=" << format_weapons(data.lucia.weapons) << "\n";
    }
    body << "medkits=" << data.medkits << "\n";
    body << "fuel_cans=" << data.fuel_cans << "\n";
    body << "survival_day=" << data.survival_day << "\n";
    if (!data.inventory_blob.empty()) {
        body << "inventory_blob=" << sanitize_single_line(data.inventory_blob) << "\n";
    }
    if (!data.safehouse_kv.empty()) {
        body << "safehouse_kv=" << sanitize_single_line(data.safehouse_kv) << "\n";
    }

    const std::string payload = body.str();
    const uint32_t crc = compute_crc32(payload);
    char crc_buf[16]{};
    std::snprintf(crc_buf, sizeof(crc_buf), "%08X", crc);
    return payload + "crc32=" + std::string(crc_buf) + "\n";
}

SaveError SaveEngine::deserialize_record(const std::string& raw, WorldSaveData& out, std::string* detail_out) {
    const std::string marker = "crc32=";
    const size_t pos = raw.rfind(marker);
    if (pos == std::string::npos) {
        if (detail_out) *detail_out = "Missing CRC32 trailer";
        return SaveError::VerificationFailed;
    }

    const std::string payload = raw.substr(0, pos);
    std::string crc_hex = raw.substr(pos + marker.size());
    while (!crc_hex.empty() && (crc_hex.back() == '\n' || crc_hex.back() == '\r' || crc_hex.back() == ' ')) {
        crc_hex.pop_back();
    }

    char expected_buf[16]{};
    std::snprintf(expected_buf, sizeof(expected_buf), "%08X", compute_crc32(payload));
    if (crc_hex != expected_buf) {
        if (detail_out) *detail_out = "CRC32 checksum mismatch";
        return SaveError::VerificationFailed;
    }

    WorldSaveData parsed{};
    bool saw_magic = false;
    bool saw_version = false;
    bool saw_world_id = false;

    auto parse_weapons = [](const std::string& raw_list, std::vector<SavedWeapon>& dst) {
        dst.clear();
        std::istringstream ws(raw_list);
        std::string tok;
        while (std::getline(ws, tok, ',')) {
            if (tok.empty()) continue;
            const size_t c1 = tok.find(':');
            const size_t c2 = (c1 != std::string::npos) ? tok.find(':', c1 + 1) : std::string::npos;
            if (c1 == std::string::npos || c2 == std::string::npos) continue;
            SavedWeapon sw{};
            sw.weapon_hash = static_cast<uint32_t>(std::stoul(tok.substr(0, c1), nullptr, 16));
            sw.ammo_hash = static_cast<uint32_t>(std::stoul(tok.substr(c1 + 1, c2 - c1 - 1), nullptr, 16));
            sw.ammo = std::max(0, std::stoi(tok.substr(c2 + 1)));
            if (sw.weapon_hash != 0 && dst.size() < 128) {
                dst.push_back(sw);
            }
        }
    };

    std::istringstream ss(payload);
    std::string line;
    try {
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            const size_t eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string k = line.substr(0, eq);
            const std::string v = line.substr(eq + 1);
            if (k == "magic") {
                if (v != "ZMSV") {
                    if (detail_out) *detail_out = "Invalid save magic";
                    return SaveError::VerificationFailed;
                }
                saw_magic = true;
            } else if (k == "format_version") {
                parsed.format_version = static_cast<uint32_t>(std::stoul(v));
                saw_version = true;
            } else if (k == "world_id") {
                parsed.world_id = v;
                saw_world_id = !v.empty();
            } else if (k == "saved_at_utc") {
                parsed.saved_at_utc = v;
            } else if (k == "game_time_minutes") {
                parsed.game_time_minutes = std::stoi(v);
            } else if (k == "active_hero") {
                parsed.active_hero = (v == "lucia") ? HeroId::Lucia : HeroId::Jason;
            } else if (k == "district") {
                parsed.district = v;
            } else if (k == "saved_from_vehicle") {
                parsed.saved_from_vehicle = (v == "1");
            } else if (k == "jason_health") {
                parsed.jason.health = std::stof(v);
            } else if (k == "jason_x") {
                parsed.jason.x = std::stod(v);
            } else if (k == "jason_y") {
                parsed.jason.y = std::stod(v);
            } else if (k == "jason_z") {
                parsed.jason.z = std::stod(v);
            } else if (k == "jason_heading") {
                parsed.jason.heading = std::stof(v);
            } else if (k == "jason_in_interior") {
                parsed.jason.in_interior = (v == "1");
            } else if (k == "jason_infection_pct") {
                parsed.jason.infection_pct = std::clamp(std::stof(v), 0.0f, 100.0f);
            } else if (k == "jason_equipped_weapon") {
                parsed.jason.equipped_weapon = static_cast<uint32_t>(std::stoul(v, nullptr, 16));
            } else if (k == "jason_weapons") {
                parse_weapons(v, parsed.jason.weapons);
            } else if (k == "lucia_health") {
                parsed.lucia.health = std::stof(v);
            } else if (k == "lucia_x") {
                parsed.lucia.x = std::stod(v);
            } else if (k == "lucia_y") {
                parsed.lucia.y = std::stod(v);
            } else if (k == "lucia_z") {
                parsed.lucia.z = std::stod(v);
            } else if (k == "lucia_heading") {
                parsed.lucia.heading = std::stof(v);
            } else if (k == "lucia_in_interior") {
                parsed.lucia.in_interior = (v == "1");
            } else if (k == "lucia_infection_pct") {
                parsed.lucia.infection_pct = std::clamp(std::stof(v), 0.0f, 100.0f);
            } else if (k == "lucia_equipped_weapon") {
                parsed.lucia.equipped_weapon = static_cast<uint32_t>(std::stoul(v, nullptr, 16));
            } else if (k == "lucia_weapons") {
                parse_weapons(v, parsed.lucia.weapons);
            } else if (k == "medkits") {
                parsed.medkits = std::max(0, std::stoi(v));
            } else if (k == "fuel_cans") {
                parsed.fuel_cans = std::clamp(std::stoi(v), 0, 99);
            } else if (k == "survival_day") {
                parsed.survival_day = std::clamp(std::stoi(v), 1, 9999);
            } else if (k == "inventory_blob") {
                parsed.inventory_blob = v;
            } else if (k == "safehouse_kv") {
                parsed.safehouse_kv = v;
            }
        }
    } catch (...) {
        if (detail_out) *detail_out = "Malformed numeric field in save";
        return SaveError::VerificationFailed;
    }

    if (!saw_magic || !saw_version || !saw_world_id) {
        if (detail_out) *detail_out = "Missing required save header fields";
        return SaveError::VerificationFailed;
    }

    if (parsed.format_version == 0u) {
        if (detail_out) *detail_out = "Invalid format_version=0";
        return SaveError::VerificationFailed;
    }
    if (parsed.format_version > kSaveFormatVersion) {
        if (detail_out) {
            *detail_out = "Save format version " + std::to_string(parsed.format_version) +
                          " is newer than supported version " + std::to_string(kSaveFormatVersion);
        }
        return SaveError::NewerFormatVersion;
    }

    out = std::move(parsed);
    return SaveError::Ok;
}

SaveError SaveEngine::write_file_flushed(const std::filesystem::path& path, const std::string& content) const {
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return SaveError::IoFailure;
    }

    DWORD written = 0;
    const BOOL ok_write = WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    const BOOL ok_flush = ok_write ? FlushFileBuffers(h) : FALSE;
    CloseHandle(h);

    if (!ok_write || !ok_flush || written != content.size()) {
        return SaveError::IoFailure;
    }
    return SaveError::Ok;
}

SaveError SaveEngine::update_last_good_slot(const std::string& profile_id, int slot) const {
    const auto pdir = profile_dir(profile_id);
    std::error_code ec;
    std::filesystem::create_directories(pdir, ec);
    if (ec) {
        return SaveError::IoFailure;
    }

    const std::string payload = "last_good_slot=" + std::to_string(slot) + "\nupdated_at_utc=" + current_utc_iso() + "\n";
    char crc_buf[16]{};
    std::snprintf(crc_buf, sizeof(crc_buf), "%08X", compute_crc32(payload));
    const std::string full = payload + "crc32=" + std::string(crc_buf) + "\n";

    const auto tmp = pdir / "profile_index.zmidx.tmp";
    const auto dst = pdir / "profile_index.zmidx";
    if (write_file_flushed(tmp, full) != SaveError::Ok) {
        return SaveError::IoFailure;
    }
    if (!atomic_replace_file(tmp, dst)) {
        return SaveError::IoFailure;
    }
    return SaveError::Ok;
}

SaveError SaveEngine::save_slot(
    const std::string& profile_id,
    int slot,
    const WorldSaveData& data,
    std::string* detail_out,
    bool replace_world_clear_old_backup) const {
    if (!is_valid_profile_id(profile_id)) {
        if (detail_out) *detail_out = "Refusing save: profile ID is undefined or invalid";
        return SaveError::InvalidProfileId;
    }
    if (!is_valid_slot(slot)) {
        if (detail_out) *detail_out = "Invalid slot index (expected 1 or 2)";
        return SaveError::InvalidSlot;
    }
    if (data.world_id.empty()) {
        if (detail_out) *detail_out = "world_id must be non-empty";
        return SaveError::VerificationFailed;
    }
    if (data.format_version > kSaveFormatVersion) {
        if (detail_out) *detail_out = "Cannot write format version newer than engine";
        return SaveError::NewerFormatVersion;
    }

    const auto sdir = slot_dir(profile_id, slot);
    std::error_code ec;
    std::filesystem::create_directories(sdir, ec);
    if (ec) {
        if (detail_out) *detail_out = "Failed to create slot directory";
        return SaveError::IoFailure;
    }

    const auto primary = sdir / "world.zmsave";
    const auto backup = sdir / "world.zmsave.bak";
    const auto tmp = sdir / "world.zmsave.tmp";

    // Guard: never overwrite a save written by a newer version!
    std::string existing_raw;
    WorldSaveData existing_parsed{};
    bool existing_valid = false;
    if (std::filesystem::exists(primary) && read_entire_file(primary, existing_raw)) {
        std::string parse_detail;
        const SaveError err = deserialize_record(existing_raw, existing_parsed, &parse_detail);
        if (err == SaveError::NewerFormatVersion) {
            if (detail_out) *detail_out = parse_detail;
            return SaveError::NewerFormatVersion;
        }
        existing_valid = (err == SaveError::Ok);
    }

    // Also guard against overwriting a newer-version backup if primary was missing/corrupt
    std::string existing_bak_raw;
    if (std::filesystem::exists(backup) && read_entire_file(backup, existing_bak_raw)) {
        WorldSaveData bak_parsed{};
        std::string bak_detail;
        if (deserialize_record(existing_bak_raw, bak_parsed, &bak_detail) == SaveError::NewerFormatVersion) {
            if (detail_out) *detail_out = bak_detail;
            return SaveError::NewerFormatVersion;
        }
    }

    // 1. Serialize & write to temp file with write-through flush
    const std::string serialized = serialize_record(data);
    if (write_file_flushed(tmp, serialized) != SaveError::Ok) {
        if (detail_out) *detail_out = "Failed writing temporary save file";
        return SaveError::IoFailure;
    }

    // 2. Re-read & verify temp file BEFORE touching primary or backup
    std::string verify_raw;
    WorldSaveData verify_parsed{};
    if (!read_entire_file(tmp, verify_raw) || deserialize_record(verify_raw, verify_parsed, detail_out) != SaveError::Ok) {
        std::filesystem::remove(tmp, ec);
        return SaveError::VerificationFailed;
    }

    // 3. Preserve previous valid primary as backup ONLY when saving the SAME world_id
    //    (v0.0.2 §5: after confirmed slot replacement with a new world, old backup must NOT impersonate the new world!)
    const bool same_world = existing_valid && (existing_parsed.world_id == data.world_id);
    if (same_world && !replace_world_clear_old_backup) {
        const auto bak_tmp = sdir / "world.zmsave.bak.tmp";
        if (write_file_flushed(bak_tmp, existing_raw) != SaveError::Ok || !atomic_replace_file(bak_tmp, backup)) {
            std::filesystem::remove(tmp, ec);
            if (detail_out) *detail_out = "Failed preserving previous good backup";
            return SaveError::IoFailure;
        }
    }

    // 4. Atomic replacement of primary save
    if (!atomic_replace_file(tmp, primary)) {
        if (detail_out) *detail_out = "Atomic replace of primary save failed";
        return SaveError::IoFailure;
    }

    // 5. After confirmed new-world primary commit, remove stale backup from previous world
    if (replace_world_clear_old_backup || (existing_valid && existing_parsed.world_id != data.world_id)) {
        std::filesystem::remove(backup, ec);
    }

    // 6. Update profile's last_good_slot pointer
    const SaveError idx_err = update_last_good_slot(profile_id, slot);
    if (idx_err != SaveError::Ok) {
        if (detail_out) *detail_out = "Saved slot, but failed updating profile index";
        return idx_err;
    }

    if (detail_out) *detail_out = "Saved and verified";
    return SaveError::Ok;
}

SlotInspection SaveEngine::inspect_slot(const std::string& profile_id, int slot) const {
    SlotInspection info{};
    info.slot = slot;

    if (!is_valid_profile_id(profile_id)) {
        info.status = SaveError::InvalidProfileId;
        info.detail = "Invalid or undefined profile ID";
        info.ui_label_ru = slot_status_label_ru(info.status);
        return info;
    }
    if (!is_valid_slot(slot)) {
        info.status = SaveError::InvalidSlot;
        info.detail = "Invalid slot index";
        info.ui_label_ru = slot_status_label_ru(info.status);
        return info;
    }

    const auto sdir = slot_dir(profile_id, slot);
    const auto primary = sdir / "world.zmsave";
    const auto backup = sdir / "world.zmsave.bak";
    std::error_code ec_p;
    std::error_code ec_b;
    const bool has_primary = std::filesystem::exists(primary, ec_p);
    const bool has_backup = std::filesystem::exists(backup, ec_b);
    if (ec_p || ec_b) {
        info.status = SaveError::IoFailure;
        info.detail = "Filesystem error inspecting slot";
        info.ui_label_ru = slot_status_label_ru(info.status);
        return info;
    }

    if (!has_primary && !has_backup) {
        info.status = SaveError::EmptySlot;
        info.detail = "Empty";
        info.ui_label_ru = slot_status_label_ru(info.status);
        return info;
    }

    WorldSaveData primary_data{};
    std::string primary_err;
    SaveError primary_status = SaveError::EmptySlot;
    if (has_primary) {
        std::string raw;
        if (read_entire_file(primary, raw)) {
            primary_status = deserialize_record(raw, primary_data, &primary_err);
        } else {
            primary_status = SaveError::IoFailure;
            primary_err = "Unreadable primary file";
        }
    }

    WorldSaveData backup_data{};
    std::string backup_err;
    SaveError backup_status = SaveError::EmptySlot;
    if (has_backup) {
        std::string raw;
        if (read_entire_file(backup, raw)) {
            backup_status = deserialize_record(raw, backup_data, &backup_err);
        } else {
            backup_status = SaveError::IoFailure;
            backup_err = "Unreadable backup file";
        }
    }

    info.has_backup = (backup_status == SaveError::Ok);

    if (primary_status == SaveError::Ok) {
        info.status = SaveError::Ok;
        info.summary = primary_data;
        info.detail = "Valid";
    } else if (primary_status == SaveError::NewerFormatVersion) {
        info.status = SaveError::NewerFormatVersion;
        info.detail = primary_err;
    } else if (backup_status == SaveError::Ok) {
        info.status = SaveError::CorruptedPrimaryBackupAvailable;
        info.summary = backup_data;
        info.detail = "Primary corrupted (" + primary_err + "); valid backup available";
    } else if (backup_status == SaveError::NewerFormatVersion) {
        info.status = SaveError::NewerFormatVersion;
        info.detail = backup_err;
    } else if (primary_status == SaveError::IoFailure || backup_status == SaveError::IoFailure) {
        info.status = SaveError::IoFailure;
        info.detail = "I/O read error; original slot files preserved untouched";
    } else {
        info.status = SaveError::BothCorrupted;
        info.detail = "Both primary and backup are corrupted; files preserved untouched on disk";
    }

    info.ui_label_ru = slot_status_label_ru(info.status);
    return info;
}

std::vector<SlotInspection> SaveEngine::list_slots(const std::string& profile_id) const {
    std::vector<SlotInspection> out;
    out.push_back(inspect_slot(profile_id, 1));
    out.push_back(inspect_slot(profile_id, 2));
    return out;
}

LoadResult SaveEngine::load_slot(const std::string& profile_id, int slot, bool allow_backup_recovery) const {
    LoadResult res{};
    const SlotInspection info = inspect_slot(profile_id, slot);
    res.status = info.status;
    res.detail = info.detail;

    if (info.status == SaveError::Ok && info.summary.has_value()) {
        res.data = info.summary;
        res.recovered_from_backup = false;
        return res;
    }
    if (info.status == SaveError::CorruptedPrimaryBackupAvailable && info.summary.has_value()) {
        if (!allow_backup_recovery) {
            return res; // UI must explicitly prompt user to restore backup
        }
        res.status = SaveError::Ok;
        res.data = info.summary;
        res.recovered_from_backup = true;
        res.detail = "Recovered from last known good backup";
        return res;
    }
    return res;
}

LoadResult SaveEngine::load_world_snapshot(
    const std::string& profile_id,
    int slot,
    const std::string& expected_world_id,
    bool allow_backup_recovery) const {
    LoadResult res = load_slot(profile_id, slot, allow_backup_recovery);
    if (res.status == SaveError::Ok && res.data.has_value()) {
        if (!expected_world_id.empty() && res.data->world_id != expected_world_id) {
            res.status = SaveError::WorldIdMismatch;
            res.data.reset();
            res.detail = "World ID mismatch in slot " + std::to_string(slot) +
                         " (expected " + expected_world_id + "); refusing cross-world load";
        }
    }
    return res;
}

std::optional<int> SaveEngine::get_last_good_slot(const std::string& profile_id) const {
    if (!is_valid_profile_id(profile_id)) {
        return std::nullopt;
    }
    const auto idx_path = profile_dir(profile_id) / "profile_index.zmidx";
    std::string raw;
    if (read_entire_file(idx_path, raw)) {
        const size_t pos = raw.rfind("crc32=");
        if (pos != std::string::npos) {
            const std::string payload = raw.substr(0, pos);
            std::string crc_hex = raw.substr(pos + 6);
            while (!crc_hex.empty() && (crc_hex.back() == '\n' || crc_hex.back() == '\r')) {
                crc_hex.pop_back();
            }
            char expected[16]{};
            std::snprintf(expected, sizeof(expected), "%08X", compute_crc32(payload));
            if (crc_hex == expected) {
                const size_t key_pos = payload.find("last_good_slot=");
                if (key_pos != std::string::npos) {
                    const int slot = std::atoi(payload.c_str() + key_pos + 15);
                    if (is_valid_slot(slot)) {
                        const auto insp = inspect_slot(profile_id, slot);
                        if (insp.status == SaveError::Ok || insp.status == SaveError::CorruptedPrimaryBackupAvailable) {
                            return slot;
                        }
                    }
                }
            }
        }
    }

    // Fallback ONLY within THIS profile's own slots 1..2 (never across other profiles!)
    for (int s = kMinSlot; s <= kMaxSlot; ++s) {
        const auto insp = inspect_slot(profile_id, s);
        if (insp.status == SaveError::Ok) {
            return s;
        }
    }
    return std::nullopt;
}

LoadResult SaveEngine::load_continue(const std::string& profile_id, bool allow_backup_recovery) const {
    LoadResult res{};
    if (!is_valid_profile_id(profile_id)) {
        res.status = SaveError::InvalidProfileId;
        res.detail = "Profile ID undefined";
        return res;
    }
    const auto slot_opt = get_last_good_slot(profile_id);
    if (!slot_opt.has_value()) {
        res.status = SaveError::EmptySlot;
        res.detail = "No valid ZombieMode save exists for this profile";
        return res;
    }
    return load_slot(profile_id, *slot_opt, allow_backup_recovery);
}

} // namespace zm
