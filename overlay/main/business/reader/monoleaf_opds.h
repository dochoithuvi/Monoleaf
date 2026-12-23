#pragma once

/**
 * @file monoleaf_opds.h
 * @brief Monoleaf OPDS client: saved catalogs, feed requests and downloads into the Library.
 *
 * - Catalogs live in NVS (namespace "ml_opds"), at most kMaxCatalogs. Username and
 *   password are optional; the password is kept on the device because HTTP Basic
 *   authentication needs it for every request.
 * - Plain HTTP is allowed (home servers on the LAN). Credentials are only sent to the
 *   catalog's own origin, never to a redirect target on another host.
 * - Downloads go to the books folder. A file with the same name is replaced (daily
 *   news EPUBs), never duplicated; the old file stays until the new one is complete.
 *
 * Callbacks run on a worker task: post to the UI with ScreenLvAsync.
 */
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "business/reader/monoleaf_opds_feed.h"

struct OpdsCatalog {
    std::string name;
    std::string url;
    std::string username;  ///< optional
    std::string password;  ///< optional
};

inline constexpr int kOpdsMaxCatalogs = 6;

std::vector<OpdsCatalog> OpdsLoadCatalogs();
bool OpdsSaveCatalogs(const std::vector<OpdsCatalog>& catalogs);

/** @brief Display name: the saved name, else the host of the URL. */
std::string OpdsCatalogLabel(const OpdsCatalog& catalog);

/** @brief Add "http://" when the user typed no scheme; trims spaces. */
std::string OpdsNormalizeUrl(std::string url);

struct OpdsPage {
    bool ok = false;
    std::string error;      ///< one sentence for the user when !ok
    std::string url;        ///< final URL after redirects
    ml_opds::Feed feed;
};

/**
 * @brief Fetch and parse one feed page on a network worker.
 * @return false when the request could not be queued.
 */
bool OpdsFetchFeed(const OpdsCatalog& catalog, const std::string& url, std::function<void(OpdsPage)> done);

/** @brief Turn a feed's search link into a URL for @p terms (fetches the OpenSearch description if needed). */
bool OpdsSearch(const OpdsCatalog& catalog, const ml_opds::Feed& feed, const std::string& terms,
                std::function<void(OpdsPage)> done);

struct OpdsDownloadResult {
    bool ok = false;
    bool cancelled = false;
    bool replaced = false;  ///< a book with the same file name was replaced
    std::string error;
    std::string path;       ///< full path of the saved book
    std::string file_name;
};

/**
 * @brief Download an entry's book into the Library.
 * @param progress permille 0..1000, or -1 when the size is unknown (bytes so far given).
 */
bool OpdsDownload(const OpdsCatalog& catalog, const ml_opds::Entry& entry,
                  std::function<void(int permille, uint64_t bytes)> progress,
                  std::function<void(OpdsDownloadResult)> done);

/** @brief Stop the running feed or search request (safe from any task). Downloads continue. */
void OpdsCancel();

/** @brief Stop the running download; the partial file is removed and an older copy is kept. */
void OpdsCancelDownload();

/** @brief Whether a download is running. */
bool OpdsDownloadBusy();
