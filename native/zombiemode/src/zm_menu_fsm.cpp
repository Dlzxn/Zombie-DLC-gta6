#include "zm_menu_fsm.hpp"

namespace zm {

ZombieMenuFsm::ZombieMenuFsm(SaveEngine& saves, IGameAdapter& adapter)
    : saves_(saves), adapter_(adapter) {
    sync_runtime_state();
}

void ZombieMenuFsm::refresh_slot_cards() {
    if (SaveEngine::is_valid_profile_id(current_profile_id_)) {
        cached_slots_ = saves_.list_slots(current_profile_id_);
    } else {
        cached_slots_.clear();
    }
}

void ZombieMenuFsm::reset_profile_bound_ui_state() {
    if (pending_load_.has_value()) {
        adapter_.cancel_world_load(pending_load_->request_id);
        pending_load_.reset();
    }
    pending_overwrite_slot_.reset();
    pending_recovery_slot_.reset();
    pending_recovery_from_death_ = false;
    active_slot_.reset();
    active_world_id_.clear();
    adapter_.set_campaign_save_guard(false);
    refresh_slot_cards();
}

void ZombieMenuFsm::sync_runtime_state() {
    last_status_ = adapter_.query_runtime_status();

    // Detect profile switch or profile loss (Test 12)
    if (last_status_.active_profile_id != current_profile_id_) {
        current_profile_id_ = last_status_.active_profile_id;
        reset_profile_bound_ui_state();
        if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
            if (state_ != MenuState::MainMenu) {
                state_ = MenuState::ProfileRequired;
                last_notice_ = "Выберите профиль, чтобы открыть сохранения";
            }
        } else if (state_ == MenuState::ProfileRequired) {
            state_ = MenuState::ZombieSubmenu;
            last_notice_ = "Профиль подтверждён; слоты обновлены";
        }
    } else {
        refresh_slot_cards();
    }

    // Detect loss of campaign save guard while active -> halt writes & abort pending load (Test 12)
    if (last_status_.save_guard_compromised || (!last_status_.can_save_safely() && state_ == MenuState::Loading)) {
        if (pending_load_.has_value()) {
            adapter_.cancel_world_load(pending_load_->request_id);
            pending_load_.reset();
            adapter_.set_campaign_save_guard(false);
            state_ = MenuState::BlockedSafety;
            last_notice_ = "Защита сохранений кампании потеряна: вход отменён, старый слот не изменён";
        }
    }
}

bool ZombieMenuFsm::can_continue() const {
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        return false;
    }
    const auto slot = saves_.get_last_good_slot(current_profile_id_);
    if (!slot.has_value()) {
        return false;
    }
    const auto insp = saves_.inspect_slot(current_profile_id_, *slot);
    return insp.status == SaveError::Ok || insp.status == SaveError::CorruptedPrimaryBackupAvailable;
}

ActionOutcome ZombieMenuFsm::fail_closed_block(const std::string& extra) {
    state_ = MenuState::BlockedSafety;
    if (!extra.empty()) {
        last_notice_ = extra;
    } else if (!last_status_.block_reason.empty()) {
        last_notice_ = "Запуск заблокирован: " + last_status_.block_reason;
    } else {
        last_notice_ = "Запуск заблокирован: условия A/B/C и защита автосохранений не подтверждены. Переход в кампанию отключён.";
    }
    return {false, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::begin_bound_load(
    int slot,
    const std::string& world_id,
    bool is_new_game,
    bool replace_existing,
    std::optional<WorldSaveData> snapshot) {
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {false, state_, last_notice_};
    }
    if (!last_status_.can_launch_world()) {
        return fail_closed_block();
    }
    if (!adapter_.set_campaign_save_guard(true)) {
        return fail_closed_block("Не удалось активировать защиту автосохранений кампании");
    }

    // Re-check runtime status after arming save guard
    last_status_ = adapter_.query_runtime_status();
    if (!last_status_.can_launch_world()) {
        adapter_.set_campaign_save_guard(false);
        return fail_closed_block();
    }

    const uint64_t req_id = next_request_id_++;
    LoadRequest req{};
    req.request_id = req_id;
    req.profile_id = current_profile_id_;
    req.slot = slot;
    req.world_id = world_id;
    req.is_new_game = is_new_game;
    req.restore_snapshot = snapshot;

    std::string err;
    if (!adapter_.begin_world_load(req, &err)) {
        adapter_.set_campaign_save_guard(false);
        last_notice_ = err.empty() ? "Не удалось начать загрузку мира" : err;
        return {false, state_, last_notice_};
    }

    PendingLoadAttempt attempt{};
    attempt.request_id = req_id;
    attempt.profile_id = current_profile_id_;
    attempt.slot = slot;
    attempt.world_id = world_id;
    attempt.is_new_game = is_new_game;
    attempt.replace_existing = replace_existing;
    attempt.target_snapshot = std::move(snapshot);
    attempt.stage = LoadStage::ValidatingProfileAndGuard;
    pending_load_ = std::move(attempt);

    state_ = MenuState::Loading;
    last_notice_ = is_new_game
                       ? ("Загрузка нового мира (слот " + std::to_string(slot) + ")")
                       : ("Загрузка мира " + world_id + " (слот " + std::to_string(slot) + ")");
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::select_zombie_mode_from_main() {
    if (is_input_locked()) {
        return {false, state_, "Ввод заблокирован во время загрузки"};
    }
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {true, state_, last_notice_};
    }
    state_ = MenuState::ZombieSubmenu;
    last_notice_ = "Открыто подменю Зомби-режима";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::press_back() {
    if (is_input_locked()) {
        return {false, state_, "Ввод заблокирован во время загрузки"};
    }
    switch (state_) {
        case MenuState::ZombieSubmenu:
        case MenuState::ProfileRequired:
        case MenuState::BlockedSafety:
            state_ = MenuState::MainMenu;
            pending_overwrite_slot_.reset();
            pending_recovery_slot_.reset();
            pending_recovery_from_death_ = false;
            last_notice_ = "Возврат в главное меню (мир не создан, кампания не запущена)";
            return {true, state_, last_notice_};
        case MenuState::NewGameSlotSelect:
        case MenuState::LoadSlotSelect:
            state_ = MenuState::ZombieSubmenu;
            return {true, state_, "Возврат в подменю Зомби-режима"};
        case MenuState::OverwriteConfirm:
            pending_overwrite_slot_.reset();
            state_ = MenuState::NewGameSlotSelect;
            last_notice_ = "Замена слота отменена; прежние данные сохранены";
            return {true, state_, last_notice_};
        case MenuState::BackupRecoveryConfirm:
            pending_recovery_slot_.reset();
            state_ = pending_recovery_from_death_ ? MenuState::DeathPrompt : MenuState::LoadSlotSelect;
            pending_recovery_from_death_ = false;
            last_notice_ = "Восстановление из резервной копии отменено";
            return {true, state_, last_notice_};
        case MenuState::PauseMenu:
            state_ = MenuState::InWorld;
            return {true, state_, "Возврат в игру"};
        case MenuState::DeathPrompt:
            active_slot_.reset();
            active_world_id_.clear();
            adapter_.set_campaign_save_guard(false);
            state_ = MenuState::ZombieSubmenu;
            last_notice_ = "Возврат в меню режима без перехода в кампанию";
            return {true, state_, last_notice_};
        default:
            return {false, state_, "Назад недоступно"};
    }
}

ActionOutcome ZombieMenuFsm::press_continue(bool allow_backup_recovery) {
    if (is_input_locked()) {
        return {false, state_, "Повторный ввод проигнорирован во время загрузки"};
    }
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {false, state_, last_notice_};
    }
    const auto slot = saves_.get_last_good_slot(current_profile_id_);
    if (!slot.has_value()) {
        last_notice_ = "Продолжить недоступно: нет исправного сохранения режима";
        return {false, state_, last_notice_};
    }
    const auto loaded = saves_.load_slot(current_profile_id_, *slot, allow_backup_recovery);
    if (loaded.status == SaveError::CorruptedPrimaryBackupAvailable) {
        pending_recovery_slot_ = *slot;
        pending_recovery_from_death_ = false;
        state_ = MenuState::BackupRecoveryConfirm;
        last_notice_ = "Основной файл слота " + std::to_string(*slot) + " повреждён. Восстановить резервную копию?";
        return {true, state_, last_notice_};
    }
    if (loaded.status != SaveError::Ok || !loaded.data.has_value()) {
        last_notice_ = loaded.detail;
        return {false, state_, last_notice_};
    }
    return begin_bound_load(*slot, loaded.data->world_id, false, false, loaded.data);
}

ActionOutcome ZombieMenuFsm::open_new_game() {
    if (is_input_locked()) {
        return {false, state_, "Ввод заблокирован во время загрузки"};
    }
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {false, state_, last_notice_};
    }
    state_ = MenuState::NewGameSlotSelect;
    last_notice_ = "Выберите слот 1 или 2 для новой игры";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::pick_new_game_slot(int slot) {
    if (is_input_locked()) {
        return {false, state_, "Повторный ввод проигнорирован во время загрузки"};
    }
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {false, state_, last_notice_};
    }
    if (!SaveEngine::is_valid_slot(slot)) {
        return {false, state_, "Недопустимый номер слота"};
    }

    const auto insp = saves_.inspect_slot(current_profile_id_, slot);

    // STRICT v0.0.2 §5 / Test 14: ONLY explicitly EmptySlot is free!
    // NewerFormatVersion, BothCorrupted, IoFailure, VerificationFailed NEVER overwrite silently!
    if (insp.status == SaveError::NewerFormatVersion) {
        last_notice_ = "Слот " + std::to_string(slot) + " создан более новой версией: перезапись запрещена";
        return {false, state_, last_notice_};
    }
    if (insp.status == SaveError::BothCorrupted || insp.status == SaveError::IoFailure ||
        insp.status == SaveError::VerificationFailed) {
        last_notice_ = "Слот " + std::to_string(slot) + ": " + insp.ui_label_ru +
                       " (исходные файлы сохранены на диске; выберите другой слот)";
        return {false, state_, last_notice_};
    }
    if (insp.status == SaveError::Ok || insp.status == SaveError::CorruptedPrimaryBackupAvailable) {
        pending_overwrite_slot_ = slot;
        state_ = MenuState::OverwriteConfirm;
        if (insp.summary.has_value()) {
            last_notice_ = "Заменить слот " + std::to_string(slot) + " (" + insp.summary->saved_at_utc +
                           ", " + insp.summary->district + ")?";
        } else {
            last_notice_ = "Заменить занятый слот " + std::to_string(slot) + "?";
        }
        return {true, state_, last_notice_};
    }
    if (insp.status != SaveError::EmptySlot) {
        last_notice_ = "Слот недоступен для новой игры: " + insp.detail;
        return {false, state_, last_notice_};
    }

    const std::string new_wid = SaveEngine::generate_world_id(current_profile_id_, slot);
    return begin_bound_load(slot, new_wid, true, false, std::nullopt);
}

ActionOutcome ZombieMenuFsm::confirm_overwrite(bool confirmed) {
    if (is_input_locked()) {
        return {false, state_, "Ввод заблокирован во время загрузки"};
    }
    if (state_ != MenuState::OverwriteConfirm || !pending_overwrite_slot_.has_value()) {
        return {false, state_, "Нет ожидающего подтверждения замены"};
    }
    if (!confirmed) {
        pending_overwrite_slot_.reset();
        state_ = MenuState::NewGameSlotSelect;
        last_notice_ = "Замена отменена; существующий мир сохранён";
        return {true, state_, last_notice_};
    }
    const int target_slot = *pending_overwrite_slot_;
    pending_overwrite_slot_.reset();
    // Do NOT erase old slot yet! Erasure occurs ONLY after new world loads and writes its first verified snapshot.
    const std::string new_wid = SaveEngine::generate_world_id(current_profile_id_, target_slot);
    return begin_bound_load(target_slot, new_wid, true, true, std::nullopt);
}

ActionOutcome ZombieMenuFsm::open_load_menu() {
    if (is_input_locked()) {
        return {false, state_, "Ввод заблокирован во время загрузки"};
    }
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {false, state_, last_notice_};
    }
    state_ = MenuState::LoadSlotSelect;
    last_notice_ = "Выберите слот 1 или 2 для загрузки";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::pick_load_slot(int slot) {
    if (is_input_locked()) {
        return {false, state_, "Повторный ввод проигнорирован во время загрузки"};
    }
    sync_runtime_state();
    if (!SaveEngine::is_valid_profile_id(current_profile_id_)) {
        state_ = MenuState::ProfileRequired;
        last_notice_ = "Выберите профиль, чтобы открыть сохранения";
        return {false, state_, last_notice_};
    }
    if (!SaveEngine::is_valid_slot(slot)) {
        return {false, state_, "Недопустимый номер слота"};
    }
    const auto loaded = saves_.load_slot(current_profile_id_, slot, false);
    if (loaded.status == SaveError::CorruptedPrimaryBackupAvailable) {
        pending_recovery_slot_ = slot;
        pending_recovery_from_death_ = false;
        state_ = MenuState::BackupRecoveryConfirm;
        last_notice_ = "Слот " + std::to_string(slot) + " повреждён. Восстановить резервную копию?";
        return {true, state_, last_notice_};
    }
    if (loaded.status != SaveError::Ok || !loaded.data.has_value()) {
        last_notice_ = "Слот " + std::to_string(slot) + ": " + SaveEngine::slot_status_label_ru(loaded.status);
        return {false, state_, last_notice_};
    }
    return begin_bound_load(slot, loaded.data->world_id, false, false, loaded.data);
}

ActionOutcome ZombieMenuFsm::confirm_backup_recovery(bool confirmed) {
    if (is_input_locked()) {
        return {false, state_, "Ввод заблокирован во время загрузки"};
    }
    if (state_ != MenuState::BackupRecoveryConfirm || !pending_recovery_slot_.has_value()) {
        return {false, state_, "Нет ожидающего восстановления резервной копии"};
    }
    const int slot = *pending_recovery_slot_;
    const bool from_death = pending_recovery_from_death_;
    pending_recovery_slot_.reset();
    pending_recovery_from_death_ = false;
    if (!confirmed) {
        state_ = from_death ? MenuState::DeathPrompt : MenuState::LoadSlotSelect;
        last_notice_ = "Восстановление отменено";
        return {true, state_, last_notice_};
    }
    const auto loaded = from_death
                            ? saves_.load_world_snapshot(current_profile_id_, slot, active_world_id_, true)
                            : saves_.load_slot(current_profile_id_, slot, true);
    if (loaded.status != SaveError::Ok || !loaded.data.has_value()) {
        state_ = from_death ? MenuState::DeathPrompt : MenuState::LoadSlotSelect;
        last_notice_ = loaded.detail;
        return {false, state_, last_notice_};
    }
    return begin_bound_load(slot, loaded.data->world_id, false, false, loaded.data);
}

ActionOutcome ZombieMenuFsm::poll_loading() {
    if (state_ != MenuState::Loading || !pending_load_.has_value()) {
        return {false, state_, "Загрузка не активна"};
    }

    // Re-check live profile and save guard BEFORE accepting any completion!
    const PendingLoadAttempt attempt = *pending_load_;
    sync_runtime_state();
    if (!pending_load_.has_value() || state_ != MenuState::Loading) {
        return {false, state_, last_notice_};
    }
    if (current_profile_id_ != attempt.profile_id || !last_status_.can_launch_world()) {
        adapter_.cancel_world_load(attempt.request_id);
        pending_load_.reset();
        adapter_.set_campaign_save_guard(false);
        return fail_closed_block("Профиль или защита изменились во время загрузки; попытка отменена");
    }

    const LoadPollResult poll = adapter_.poll_world_load(attempt.request_id);
    // Ignore stale / late responses from any previous/cancelled attempt (Test 12)!
    if (poll.request_id != attempt.request_id) {
        return {false, state_, "Игнорирован запоздалый ответ от другой попытки загрузки"};
    }

    pending_load_->stage = poll.stage;

    if (poll.stage == LoadStage::Failed || poll.stage == LoadStage::TimedOut || poll.stage == LoadStage::Cancelled) {
        adapter_.cancel_world_load(attempt.request_id);
        pending_load_.reset();
        adapter_.set_campaign_save_guard(false);
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = poll.detail.empty()
                           ? "Загрузка прервана; прежний слот сохранён без изменений"
                           : (poll.detail + " (прежний слот сохранён)");
        return {false, state_, last_notice_};
    }

    if (poll.stage != LoadStage::Ready) {
        return {true, state_, poll.detail.empty() ? "Загрузка..." : poll.detail};
    }

    // LoadStage::Ready — verify actual snapshot and profile/world binding!
    if (!poll.confirmed_snapshot.has_value()) {
        adapter_.cancel_world_load(attempt.request_id);
        pending_load_.reset();
        adapter_.set_campaign_save_guard(false);
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Адаптер не подтвердил фактическое состояние мира; вход отменён";
        return {false, state_, last_notice_};
    }

    WorldSaveData confirmed = *poll.confirmed_snapshot;
    if (confirmed.world_id != attempt.world_id) {
        adapter_.cancel_world_load(attempt.request_id);
        pending_load_.reset();
        adapter_.set_campaign_save_guard(false);
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Несоответствие ID мира при загрузке; вход отменён";
        return {false, state_, last_notice_};
    }

    if (attempt.is_new_game) {
        std::string save_err;
        const SaveError s = saves_.save_slot(
            attempt.profile_id,
            attempt.slot,
            confirmed,
            &save_err,
            /*replace_world_clear_old_backup=*/attempt.replace_existing);
        if (s != SaveError::Ok) {
            adapter_.cancel_world_load(attempt.request_id);
            pending_load_.reset();
            adapter_.set_campaign_save_guard(false);
            state_ = MenuState::ZombieSubmenu;
            last_notice_ = "Ошибка первой записи нового мира (" + save_err + "); прежний слот не тронут";
            return {false, state_, last_notice_};
        }
    }

    active_slot_ = attempt.slot;
    active_world_id_ = attempt.world_id;
    pending_load_.reset();
    refresh_slot_cards();
    state_ = MenuState::InWorld;
    last_notice_ = "Мир загружен (слот " + std::to_string(*active_slot_) + ")";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::cancel_loading() {
    if (state_ != MenuState::Loading || !pending_load_.has_value()) {
        return {false, state_, "Загрузка не выполняется"};
    }
    adapter_.cancel_world_load(pending_load_->request_id);
    pending_load_.reset();
    adapter_.set_campaign_save_guard(false);
    state_ = MenuState::ZombieSubmenu;
    last_notice_ = "Загрузка отменена; прежние сохранения не изменены";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::open_pause() {
    if (state_ != MenuState::InWorld) {
        return {false, state_, "Пауза недоступна вне мира"};
    }
    state_ = MenuState::PauseMenu;
    return {true, state_, "Меню паузы Зомби-режима"};
}

ActionOutcome ZombieMenuFsm::pause_save() {
    if (state_ != MenuState::PauseMenu || !active_slot_.has_value()) {
        return {false, state_, "Сохранение доступно только в паузе активного мира"};
    }
    sync_runtime_state();
    if (!last_status_.can_save_safely() || !active_slot_.has_value()) {
        last_notice_ = "Сохранение заблокировано: потеряна защита или профиль";
        return {false, state_, last_notice_};
    }
    const auto live = adapter_.capture_live_world_state(active_world_id_);
    if (!live.has_value()) {
        last_notice_ = "Не удалось прочитать безопасное состояние мира; продолжите игру и повторите";
        return {false, state_, last_notice_};
    }
    std::string detail;
    const SaveError s = saves_.save_slot(current_profile_id_, *active_slot_, *live, &detail, false);
    if (s != SaveError::Ok) {
        last_notice_ = "Ошибка сохранения (" + detail + "); вы можете продолжить игру и повторить";
        return {false, state_, last_notice_};
    }
    refresh_slot_cards();
    last_notice_ = "Мир сохранён в слот " + std::to_string(*active_slot_);
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::pause_save_to_slot(int target_slot) {
    if (!SaveEngine::is_valid_slot(target_slot)) {
        return {false, state_, "Некорректный слот сохранения"};
    }
    if (state_ != MenuState::PauseMenu && state_ != MenuState::InWorld) {
        return {false, state_, "Сохранение доступно только в активном мире"};
    }
    sync_runtime_state();
    if (!last_status_.can_save_safely() || !SaveEngine::is_valid_profile_id(current_profile_id_)) {
        last_notice_ = "Сохранение заблокировано: потеряна защита или профиль";
        return {false, state_, last_notice_};
    }

    // REVIEW-01 P0-03 FIX: Keep existing world_id when saving to active slot (preserving .bak!),
    // or bind a dedicated world_id when saving into another slot and update active_slot_/active_world_id_!
    const bool same_slot = active_slot_.has_value() && (*active_slot_ == target_slot) && !active_world_id_.empty();
    const std::string target_wid = same_slot
                                       ? active_world_id_
                                       : SaveEngine::generate_world_id(current_profile_id_, target_slot);
    const auto live = adapter_.capture_live_world_state(target_wid);
    if (!live.has_value()) {
        last_notice_ = "Не удалось прочитать безопасное состояние мира; продолжите игру и повторите";
        return {false, state_, last_notice_};
    }

    std::string detail;
    const SaveError s = saves_.save_slot(current_profile_id_, target_slot, *live, &detail, false);
    if (s != SaveError::Ok) {
        last_notice_ = "Ошибка сохранения в Слот " + std::to_string(target_slot) + " (" + detail + ")";
        return {false, state_, last_notice_};
    }
    active_slot_ = target_slot;
    active_world_id_ = target_wid;
    refresh_slot_cards();
    last_notice_ = "Мир сохранён в Слот " + std::to_string(target_slot);
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::pause_save_and_exit() {
    const auto saved = pause_save();
    if (!saved.accepted) {
        // Stay in game when save fails!
        return saved;
    }
    const ExitResult ex = adapter_.exit_zombie_world();
    active_slot_.reset();
    active_world_id_.clear();
    adapter_.set_campaign_save_guard(false);
    if (ex.safe_main_menu_supported && ex.exited_to_main_menu) {
        state_ = MenuState::MainMenu;
        last_notice_ = "Сохранено. Выход в главное меню выполнен.";
    } else {
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Сохранено успешно. Безопасный возврат в главное меню недоступен — закройте игру.";
    }
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::on_player_death() {
    if (state_ != MenuState::InWorld || !active_slot_.has_value()) {
        return {false, state_, "Не в активном мире"};
    }
    sync_runtime_state();
    if (!active_slot_.has_value()) {
        return {false, state_, last_notice_};
    }
    const auto insp = saves_.inspect_slot(current_profile_id_, *active_slot_);
    if (insp.status == SaveError::Ok || insp.status == SaveError::CorruptedPrimaryBackupAvailable) {
        state_ = MenuState::DeathPrompt;
        last_notice_ = "Герой погиб. Загрузить последнее сохранение текущего мира (слот " +
                       std::to_string(*active_slot_) + ")?";
    } else {
        active_slot_.reset();
        active_world_id_.clear();
        adapter_.set_campaign_save_guard(false);
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Нет исправного сохранения текущего мира; возврат в меню режима";
    }
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::death_reload_active_world(bool allow_backup_recovery) {
    if (state_ != MenuState::DeathPrompt || !active_slot_.has_value()) {
        return {false, state_, "Нет активного экрана смерти"};
    }
    sync_runtime_state();
    if (!active_slot_.has_value()) {
        return {false, state_, last_notice_};
    }
    // STRICT v0.0.2 §5 / Test 09: reload THIS active_slot_ & active_world_id_, NOT global Continue!
    const int slot = *active_slot_;
    const std::string wid = active_world_id_;
    const auto loaded = saves_.load_world_snapshot(current_profile_id_, slot, wid, allow_backup_recovery);
    if (loaded.status == SaveError::CorruptedPrimaryBackupAvailable) {
        pending_recovery_slot_ = slot;
        pending_recovery_from_death_ = true;
        state_ = MenuState::BackupRecoveryConfirm;
        last_notice_ = "Основная копия текущего мира повреждена. Восстановить резервную копию слота " + std::to_string(slot) + "?";
        return {true, state_, last_notice_};
    }
    if (loaded.status != SaveError::Ok || !loaded.data.has_value()) {
        active_slot_.reset();
        active_world_id_.clear();
        adapter_.set_campaign_save_guard(false);
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Не удалось загрузить текущий мир (" + loaded.detail + "); возврат в меню режима";
        return {false, state_, last_notice_};
    }
    return begin_bound_load(slot, wid, false, false, loaded.data);
}

} // namespace zm
