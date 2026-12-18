#pragma once

#include <algorithm>
#include "business/reader/monoleaf_opds.h"

inline constexpr int kOpdsDefaultsRevision = 2;

// Only used for one-time migration. No connection, credentials or downloads
// are created until the user explicitly opens a catalog.
inline void OpdsAppendDefaultCatalogs(std::vector<OpdsCatalog>& catalogs) {
    struct Preset { const char* name; const char* url; const char* host; };
    static constexpr Preset presets[] = {
        {"Project Gutenberg", "https://www.gutenberg.org/ebooks/search.opds/", "gutenberg.org"},
        {"Unglue.it", "https://unglue.it/api/opds/epub/", "unglue.it"},
    };
    for (const auto& preset : presets) {
        if (catalogs.size() >= kOpdsMaxCatalogs) break;
        const bool present = std::any_of(catalogs.begin(), catalogs.end(), [&](const OpdsCatalog& c) {
            const auto origin = ml_opds::UrlOrigin(c.url);
            const auto scheme = origin.find("://");
            if (scheme == std::string::npos) return false;
            auto host = origin.substr(scheme + 3);
            if (host.compare(0, 4, "www.") == 0) host.erase(0, 4);
            if (host.size() > 4 && host.compare(host.size()-4, 4, ":443") == 0)
                host.resize(host.size()-4);
            else if (host.size() > 3 && host.compare(host.size()-3, 3, ":80") == 0)
                host.resize(host.size()-3);
            return host == preset.host;
        });
        if (!present) catalogs.push_back({preset.name, preset.url, {}, {}});
    }
}


inline void OpdsMigrateCatalogs(std::vector<OpdsCatalog>& catalogs, int revision) {
    if (revision >= kOpdsDefaultsRevision) return;
    // Only the unchanged, anonymous factory entry is retired.
    catalogs.erase(std::remove_if(catalogs.begin(), catalogs.end(), [](const OpdsCatalog& c) {
        return c.name == "ManyBooks" && c.url == "https://manybooks.net/opds/" &&
               c.username.empty() && c.password.empty();
    }), catalogs.end());
    if (revision < 1) OpdsAppendDefaultCatalogs(catalogs);
}
