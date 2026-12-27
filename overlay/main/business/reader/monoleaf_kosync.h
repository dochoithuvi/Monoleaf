#pragma once

/**
 * @file monoleaf_kosync.h
 * @brief Monoleaf: KOReader progress sync (kosync protocol, https://github.com/koreader/koreader-sync-server).
 *
 * Positions are exchanged as a percentage. Towards KOReader the "progress" field carries the start of the current
 * chapter as an XPointer (/body/DocFragment[n]/body), so KOReader lands on the right chapter; Monoleaf devices use
 * the exact percentage. Books are identified like KOReader's default ("binary" partial MD5 of the file), or,
 * optionally, like KOReader's "Filename" method (MD5 of the file name), for copies whose bytes differ.
 *
 * Sync takes at most one place on the shared network worker: it carries the latest pull and the latest position of each
 * book. A position that could not be uploaded for want of a connection is kept, also while the device is switched off,
 * and sent with the next one, unless another device has saved a newer one by then.
 *
 * All network work runs on TaskDomain::Network, file hashing on TaskDomain::Storage. Callbacks run on those worker
 * threads; UI code must hop back to the LVGL thread itself.
 */
#include <functional>
#include <cstdint>
#include <string>
#include "business/reader/monoleaf_bookmark_notes.h"

struct KosyncConfig {
    bool enabled = false;
    std::string server = "https://sync.koreader.rocks";  // public KOReader sync server
    std::string username;
    std::string userkey;  // md5(password), lower-case hex; the password itself is never stored
    bool match_filename = false;  // KOReader "Filename" document matching instead of "Binary"
    bool send_bookmarks = false;  // also send the bookmarks; only a CrossPoint Sync server takes them
};

/**
 * @brief The saved configuration. Read from NVS once, then kept in RAM.
 *
 * Until KosyncConfigLoaded() this reads flash, which a task with its stack in PSRAM must never do: the flash driver
 * asserts and the device restarts. The power-off task is such a task.
 */
KosyncConfig KosyncLoadConfig();
/** @brief true once KosyncLoadConfig() answers from RAM. Any task. */
bool KosyncConfigLoaded();
/** @brief Save the configuration to NVS. */
bool KosyncSaveConfig(const KosyncConfig& config);
/** @brief md5(text) as lower-case hex, used to turn a password into the kosync user key. */
std::string KosyncMd5Hex(const std::string& text);
/** @brief Document id sent to the server: partial MD5 of the file, or md5(file name) when match_filename. */
std::string KosyncDocumentId(const KosyncConfig& config, const std::string& book_path);
/** @brief true when sync is on and an account is filled in. */
bool KosyncReady(const KosyncConfig& config);

/** @brief Check the account: done(ok, http_status_or_0). */
bool KosyncRequestAuth(const KosyncConfig& config, std::function<void(bool ok, int status)> done);

struct KosyncRemote {
    bool found = false;
    int permille = 0;         // 0..1000
    std::string device;       // device name that saved it
    bool same_device = false; // saved by this device
    bool network_unavailable = false; // only the pre-request network readiness check failed
    bool outdated = false;    // nothing new: the position the reader went back from, or older than one read here offline
};

/** @brief Fetch the saved position of a book: done(ok, remote). Only the latest pull counts; an earlier one ends with ok=false. */
bool KosyncRequestPull(const std::string& book_path, std::function<void(bool ok, const KosyncRemote& remote)> done);

/** @brief End the running or waiting pull (its done gets ok=false), so it does not hold up later uploads. Any thread. */
void KosyncCancelPull();

/**
 * @brief Upload the position of a book (fire and forget). A newer position of the same book replaces a waiting one.
 * @param done first outcome; after a connection failure the position is still kept and sent later.
 * @param chapter_index 0-based spine index of the current chapter (for the KOReader XPointer); -1 if unknown.
 * @param only_if_connected do not wake the network: skip with done(false) unless it is connected right now.
 * @param power_off the device is about to be switched off: keep the position in flash whatever the upload does.
 */
bool KosyncRequestPush(const std::string& book_path, int permille, int chapter_index,
                       std::function<void(bool)> done = {}, bool only_if_connected = false, bool power_off = false);

/** @brief true for the address of a CrossPoint Sync server: the only one that takes bookmarks. */
bool KosyncServerTakesBookmarks(const std::string& server);
/** @brief true when bookmarks are to be sent: sync is ready, the server takes them and the setting is on. */
bool KosyncSendsBookmarks(const KosyncConfig& config);
/**
 * @brief Send what the server does not know yet of the bookmarks of a book, the removed ones too (fire and forget).
 *
 * Goes after the pull and the uploads and only uses a connection that is there. Without one it waits in RAM for the
 * next; after a restart the next open of the book finds the same bookmarks again, so nothing is lost.
 */
void KosyncSendBookmarks(BookNotes book);

/** @brief Send positions that could not be uploaded before. Cheap when there are none; call it while online. */
void KosyncRetryPushes();

/**
 * @brief Remember the position the reader went back from, so a server that keeps the furthest one cannot undo it.
 * @param permille where the reader is now.
 * @param highest furthest position the server may hold from this reading; -1 forgets the book's entry.
 */
void KosyncNotePosition(const std::string& book_path, int permille, int highest);

/** @brief true when the network is connected right now (a push would not have to wake Wi-Fi). Any thread. */
bool KosyncNetworkConnected();

// Last acknowledged upload for this book in the current boot session.
int64_t KosyncLastPushTime(const std::string& book_path);
