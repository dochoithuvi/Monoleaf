#pragma once

/**
 * @file monoleaf_opds_feed.h
 * @brief Monoleaf OPDS 1.x: parse Atom catalog feeds, resolve links and name downloads.
 *
 * Pure C++ with no ESP-IDF dependency, so the same code runs in the host tests
 * (tools/test_opds_feed.cc). Network, storage and UI live in monoleaf_opds.h and
 * ui/home/monoleaf_opds_ui.cc.
 *
 * Tested against the feed shapes of Calibre (content server), Calibre-Web, COPS,
 * Kavita, Komga and Project Gutenberg: namespaced or prefixed Atom, xhtml/html/text
 * content, relative links, "subsection" and untyped navigation links, OpenSearch
 * descriptions and inline {searchTerms} templates.
 */
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ml_opds {

/** @brief Book formats Monoleaf can open after download. */
enum class Format : uint8_t { None = 0, Epub, Text };

struct Entry {
    std::string title;
    std::string author;      ///< First authors, joined with ", " (at most two, then " et al.")
    std::string summary;     ///< Plain text from <summary> or <content>, tags removed, shortened
    std::string nav_href;    ///< Resolved link to a sub-catalog (navigation entry), or empty
    std::string acq_href;    ///< Resolved link to the best supported file, or empty
    std::string acq_type;    ///< MIME type of acq_href
    Format format = Format::None;
    std::string formats;     ///< All offered formats for display, e.g. "EPUB · PDF"
    bool unsupported_only = false;  ///< Offers files, but none Monoleaf can open
};

struct Feed {
    std::string title;
    std::vector<Entry> entries;
    std::string next;             ///< rel="next", resolved
    std::string previous;         ///< rel="previous"/"prev", resolved
    std::string start;            ///< rel="start", resolved
    std::string search_template;  ///< Atom search URL with {searchTerms}, resolved
    std::string search_description;  ///< OpenSearch description document URL, resolved
};

/** @brief Upper bounds that keep a hostile or huge feed from exhausting memory. */
inline constexpr size_t kMaxEntries = 400;
inline constexpr size_t kMaxSummaryBytes = 320;
inline constexpr size_t kMaxTitleBytes = 300;

/**
 * @brief Parse an OPDS 1.x Atom feed (navigation or acquisition).
 * @param base_url URL the document came from (after redirects); relative links resolve against it.
 * @return false when the document is not an Atom feed; @p error then says why.
 */
bool ParseFeed(std::string_view xml, const std::string& base_url, Feed& out, std::string* error = nullptr);

/** @brief Find the Atom template in an OpenSearch description; empty when there is none. */
std::string ParseOpenSearch(std::string_view xml, const std::string& base_url);

/** @brief RFC 3986 reference resolution (scheme, authority, path, "." and ".." segments, query). */
std::string ResolveUrl(const std::string& base, const std::string& href);

/** @brief Percent-encode characters that may not appear raw in an HTTP request line. Existing %XX stay. */
std::string EncodeUrl(const std::string& url);

/** @brief Fill {searchTerms} (and drop other optional OpenSearch parameters). */
std::string BuildSearchUrl(const std::string& search_template, const std::string& terms);

/** @brief "scheme://host:port" of a URL, lower-cased; empty if it is not absolute. */
std::string UrlOrigin(const std::string& url);

/** @brief Standard Base64 (for HTTP Basic authentication). */
std::string Base64(std::string_view data);

/** @brief MD5 as 32 lower-case hex digits (RFC 1321). */
std::string Md5Hex(std::string_view data);

/**
 * @brief Authorization header value answering an HTTP Digest challenge (RFC 2617/7616, MD5, qop=auth).
 *
 * Calibre's content server asks for Digest over plain HTTP; Basic is used everywhere else.
 * @param challenge the WWW-Authenticate header of the 401 response
 * @param url the full request URL (its path and query become the digest uri)
 * @param cnonce client nonce (random per request)
 * @return empty when the challenge is not a Digest challenge Monoleaf can answer.
 */
std::string DigestAuthorization(const std::string& challenge, const std::string& username,
                                const std::string& password, const std::string& method, const std::string& url,
                                const std::string& cnonce);

/** @brief Decode XML/HTML character references (&amp; &#233; &#x1F600; and common named ones). */
std::string DecodeEntities(std::string_view text);

/** @brief MIME type (parameters ignored) to a format Monoleaf opens. */
Format FormatForType(std::string_view type);

/** @brief ".epub" / ".txt" for a format, empty for None. */
const char* ExtensionFor(Format format);

/**
 * @brief Choose the file name for a download.
 *
 * Order: Content-Disposition filename* (RFC 5987), then filename, then the last URL
 * path segment when it already has the right extension, then "Title - Author".
 * The result is safe on FAT/exFAT, at most ~150 bytes, and always ends in the
 * format's extension. Same book from the same server -> same name, so a new
 * download replaces the old file instead of adding a copy.
 */
std::string DownloadFileName(const std::string& content_disposition, const std::string& final_url,
                             const std::string& title, const std::string& author, Format format);

/** @brief Replace characters FAT/exFAT reject, trim, and shorten to @p max_bytes on a UTF-8 boundary. */
std::string SanitizeFileName(std::string name, size_t max_bytes);

}  // namespace ml_opds
