#pragma once

/**
 * @file monoleaf_kosync.h
 * @brief Monoleaf: KOReader progress sync (kosync protocol, https://github.com/koreader/koreader-sync-server).
 *
 * Positions are exchanged as a percentage. Towards KOReader the "progress" field carries the start of the current
 * chapter as an XPointer (/body/DocFragment[n]/body), so KOReader lands on the right chapter; Monoleaf devices use
 * the exact percentage. Books are identified like KOReader's default ("binary" partial MD5 of the file).
 *
 * All network work runs on TaskDomain::Network, file hashing on TaskDomain::Storage. Callbacks run on those worker
 * threads; UI code must hop back to the LVGL thread itself.
 */
#include <functional>
#include <string>

struct KosyncConfig {
    bool enabled = false;
    std::string server = "https://sync.koreader.rocks";  // public KOReader sync server
    std::string username;
    std::string userkey;  // md5(password), lower-case hex; the password itself is never stored
};

/** @brief Load the saved configuration from NVS. */
KosyncConfig KosyncLoadConfig();
/** @brief Save the configuration to NVS. */
bool KosyncSaveConfig(const KosyncConfig& config);
/** @brief md5(text) as lower-case hex, used to turn a password into the kosync user key. */
std::string KosyncMd5Hex(const std::string& text);
/** @brief true when sync is on and an account is filled in. */
bool KosyncReady(const KosyncConfig& config);

/** @brief Check the account: done(ok, http_status_or_0). */
bool KosyncRequestAuth(const KosyncConfig& config, std::function<void(bool ok, int status)> done);

struct KosyncRemote {
    bool found = false;
    int permille = 0;         // 0..1000
    std::string device;       // device name that saved it
    bool same_device = false; // saved by this device
};

/** @brief Fetch the saved position of a book: done(ok, remote). */
bool KosyncRequestPull(const std::string& book_path, std::function<void(bool ok, const KosyncRemote& remote)> done);

/**
 * @brief Upload the position of a book in the background.
 * @param chapter_index 0-based spine index of the current chapter (for the KOReader XPointer); -1 if unknown.
 * @param done optional, called on a worker thread with true when the server stored the position.
 * @param only_if_connected skip (done(false)) instead of waking the network when it is not up right now.
 */
bool KosyncRequestPush(const std::string& book_path, int permille, int chapter_index,
                       std::function<void(bool ok)> done = nullptr, bool only_if_connected = false);
