#pragma once
/**
 * Trial builds only, not for a release: small EPUBs made on the card, to measure a long Library without copying thousands
 * of files. They are in two folders of their own, and removing them touches only the names that are made here.
 */
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace test_books {
inline constexpr int kFlat = 2800, kAll = 5000, kPerFolder = 50;  // the first 2,800 in one folder, the others in 44

inline std::string Title(int i) {
    static const char* first[] = {"Silent", "Golden", "Lost", "Northern", "Hidden", "Last", "Winter", "Burning",
                                  "Quiet", "Broken", "Distant", "Secret", "Crimson", "Empty", "Early", "Forgotten"};
    static const char* second[] = {"River", "Garden", "Letter", "House", "Road", "Island", "Harbor",
                                   "Mountain", "Clock", "Window", "Forest", "City", "Bridge"};
    char number[16];
    std::snprintf(number, sizeof(number), " %04d", i);
    return std::string(first[i * 7 % 16]) + " " + second[i * 5 % 13] + number;
}
inline std::string Author(int i) {
    static const char* first[] = {"Anna", "Peter", "Minh", "Lan", "Karl", "Ivana", "Jose", "Yuki", "Olga", "Erik", "Maria"};
    static const char* last[] = {"Novak", "Tran", "Berg", "Silva", "Mori", "Petrov", "Lind", "Rossi", "Kovacs", "Brown",
                                 "Weber", "Dubois", "Nguyen"};
    return std::string(first[i % 11]) + " " + last[i % 13] + " " + std::to_string(i % 5 + 1);  // 715 names
}
inline std::string Folder(const std::string& books, int i) {
    if (i <= kFlat) return books + "/Monoleaf-test-A";
    char part[16];
    std::snprintf(part, sizeof(part), "/%02d", (i - kFlat - 1) / kPerFolder + 1);
    return books + "/Monoleaf-test-B" + part;
}
inline std::string Path(const std::string& books, int i) { return Folder(books, i) + "/" + Title(i) + ".epub"; }

inline uint32_t Crc(const std::string& data) {
    uint32_t crc = ~0u;
    for (unsigned char c : data) {
        crc ^= c;
        for (int k = 0; k < 8; ++k) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
    }
    return ~crc;
}
// A ZIP file with stored entries.
inline std::string Zip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, list;
    const auto put = [](std::string& to, uint32_t value, int bytes) {
        for (; bytes > 0; --bytes, value >>= 8) to.push_back(static_cast<char>(value & 255));
    };
    for (const auto& [name, data] : files) {
        const auto at = static_cast<uint32_t>(out.size()), size = static_cast<uint32_t>(data.size());
        std::string same;  // the part that both headers have
        put(same, 10, 2); put(same, 0, 2); put(same, 0, 2); put(same, 0, 2); put(same, 0x5a21, 2);
        put(same, Crc(data), 4); put(same, size, 4); put(same, size, 4);
        put(same, static_cast<uint32_t>(name.size()), 2); put(same, 0, 2);
        put(out, 0x04034b50, 4); out += same; out += name; out += data;
        put(list, 0x02014b50, 4); put(list, 10, 2); list += same;
        put(list, 0, 2); put(list, 0, 2); put(list, 0, 2); put(list, 0, 4); put(list, at, 4); list += name;
    }
    const auto start = static_cast<uint32_t>(out.size()), count = static_cast<uint32_t>(files.size());
    out += list;
    put(out, 0x06054b50, 4); put(out, 0, 2); put(out, 0, 2); put(out, count, 2); put(out, count, 2);
    put(out, static_cast<uint32_t>(list.size()), 4); put(out, start, 4); put(out, 0, 2);
    return out;
}
inline std::string Epub(int i) {
    const auto title = Title(i), author = Author(i);
    return Zip({
        {"mimetype", "application/epub+zip"},
        {"META-INF/container.xml", "<?xml version=\"1.0\"?><container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"c.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>"},
        {"c.opf", "<?xml version=\"1.0\"?><package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"i\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>" + title + "</dc:title><dc:creator>" + author + "</dc:creator><dc:language>en</dc:language><dc:identifier id=\"i\">monoleaf-test-" + std::to_string(i) + "</dc:identifier></metadata><manifest><item id=\"n\" href=\"t.ncx\" media-type=\"application/x-dtbncx+xml\"/><item id=\"p\" href=\"p.xhtml\" media-type=\"application/xhtml+xml\"/></manifest><spine toc=\"n\"><itemref idref=\"p\"/></spine></package>"},
        {"t.ncx", "<?xml version=\"1.0\"?><ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><head/><docTitle><text>" + title + "</text></docTitle><navMap><navPoint id=\"a\" playOrder=\"1\"><navLabel><text>One</text></navLabel><content src=\"p.xhtml\"/></navPoint></navMap></ncx>"},
        {"p.xhtml", "<?xml version=\"1.0\"?><html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>" + title + "</title></head><body><h1>" + title + "</h1><p>A test book by " + author + ".</p></body></html>"},
    });
}
// Book i is on the card afterwards; one that is there already is left alone.
inline bool Make(const std::string& books, int i) {
    const auto path = Path(books, i);
    struct stat st {};
    const auto data = Epub(i);
    if (stat(path.c_str(), &st) == 0 && static_cast<size_t>(st.st_size) == data.size()) return true;
    if (i == 1 || (i > kFlat && (i - kFlat - 1) % kPerFolder == 0)) {
        if (i > kFlat) mkdir((books + "/Monoleaf-test-B").c_str(), 0775);
        mkdir(Folder(books, i).c_str(), 0775);
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool written = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && written;
}
inline bool Remove(const std::string& books, int i) {
    if (unlink(Path(books, i).c_str()) != 0 && errno != ENOENT) return false;
    // A folder goes after its last book, and stays when something else is in it.
    if (i == kFlat || i == kAll || (i > kFlat && (i - kFlat) % kPerFolder == 0)) rmdir(Folder(books, i).c_str());
    if (i == kAll) rmdir((books + "/Monoleaf-test-B").c_str());
    return true;
}
/** @brief Books to have for what was typed in the search: "test2800", "test5000", "test0"; -1 for any other text. */
inline int Wanted(const std::string& typed) {
    return typed == "test2800" ? kFlat : typed == "test5000" ? kAll : typed == "test0" ? 0 : -1;
}
}  // namespace test_books
