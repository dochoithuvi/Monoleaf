#pragma once

/**
 * @file monoleaf_clippings.h
 * @brief Monoleaf: which bookmarks of a book CrossPoint Sync still has to get, and how they are written. No I/O here.
 *
 * A clipping is named by a hash of its time and text, and a removed one can never come back under its name. So each book
 * has a small list of what was sent: bookmark -> clipping, kept on the card until the server took the removal too.
 */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "business/reader/monoleaf_bookmark_notes.h"

namespace clippings {

inline constexpr size_t kBatch = 50;             // the server takes no more at once
inline constexpr size_t kMaxRows = 1024;         // 256 bookmarks and the removals still to send
inline constexpr size_t kMaxTextBytes = 4096;
inline constexpr size_t kMaxChapterChars = 64;

/** SHA-256 as lower-case hex; empty when it could not be computed. */
std::string Sha256Hex(const std::string& data);

enum class State : char {
    New = 'n',      // the server never saw it
    Tried = 't',    // sent, but no answer came: the server may have it
    Sent = 's',
    Removed = 'd',  // the bookmark is gone, the server has to be told
    Refused = 'r',  // the server said this content is wrong: not again before the bookmarks change
    RefusedRemoval = 'x',
};
struct Row {
    std::string id;
    int64_t created_at = 0;
    uint32_t bookmark = 0;
    int64_t added_at = 0;
    State state = State::New;
};

inline std::string Id(int64_t created_at, const std::string& text) {
    return Sha256Hex(std::to_string(created_at) + text).substr(0, 16);
}
inline std::string TextOf(const BookNote& note) { return book_notes::Utf8Head(note.text, kMaxTextBytes); }

/** Brings the list in line with the bookmarks there are now. @return false when a name could not be computed. */
inline bool Plan(const BookNotes& book, std::vector<Row>& rows, int64_t now) {
    const auto gone = [](const Row& row) { return row.state == State::Removed || row.state == State::RefusedRemoval; };
    std::vector<bool> used(rows.size(), false);
    std::vector<const BookNote*> added;
    for (const auto& note : book.notes) {
        size_t at = 0;
        for (; at < rows.size(); ++at) {
            const auto& row = rows[at];
            // The number of a bookmark is used again after the newest one was removed, so its text must match too.
            if (!used[at] && !gone(row) && row.bookmark == note.id && row.added_at == note.added_at &&
                row.id == Id(row.created_at, TextOf(note))) {
                break;
            }
        }
        if (at < rows.size()) {
            used[at] = true;
        } else {
            added.push_back(&note);
        }
    }
    std::vector<Row> next;
    bool changed = !added.empty();
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!used[i]) {
            if (rows[i].state == State::New) continue;
            if (!gone(rows[i])) {
                rows[i].state = State::Removed;
                changed = true;
            }
        }
        next.push_back(rows[i]);
    }
    for (const auto* note : added) {
        if (next.size() >= kMaxRows) break;
        Row row;
        row.bookmark = note->id;
        row.added_at = note->added_at;
        row.created_at = note->added_at > book_notes::kValidTime ? note->added_at : now;
        const auto taken = [&next, &row] {
            return std::any_of(next.begin(), next.end(), [&row](const Row& other) { return other.id == row.id; });
        };
        for (;; ++row.created_at) {
            row.id = Id(row.created_at, TextOf(*note));
            if (row.id.size() != 16) return false;
            if (!taken()) break;
        }
        next.push_back(std::move(row));
    }
    // The bookmarks changed: what was refused gets one more try.
    for (auto& row : next) {
        if (!changed) break;
        if (row.state == State::Refused) row.state = State::Tried;
        if (row.state == State::RefusedRemoval) row.state = State::Removed;
    }
    rows.swap(next);
    return true;
}

inline bool Pending(const Row& row) {
    return row.state == State::New || row.state == State::Tried || row.state == State::Removed;
}

inline void AddJsonString(std::string& out, const std::string& text) {
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (byte < 32) {
            char code[8];
            std::snprintf(code, sizeof(code), "\\u%04x", byte);
            out += code;
        } else {
            out += c;  // UTF-8 as it is
        }
    }
    out += '"';
}

/** The first characters, not bytes. */
inline std::string Characters(const std::string& text, size_t count) {
    size_t at = 0;
    for (; at < text.size(); ++at) {
        if ((static_cast<unsigned char>(text[at]) & 0xC0) != 0x80 && count-- == 0) break;
    }
    return text.substr(0, at);
}

inline void AddItem(std::string& out, const Row& row, const BookNote* note) {
    out += "{\"id\":\"" + row.id + "\"";
    if (note == nullptr) {
        out += ",\"deleted\":1}";
        return;
    }
    const std::string page = std::to_string(note->page);
    out += ",\"spine\":" + std::to_string(note->chapter) + ",\"start_page\":" + page + ",\"end_page\":" + page;
    // Monoleaf marks pages, not words, so these are 0. The paragraph is not known and 0 would name the first one: it is
    // left out, like the note and the colour, which a bookmark does not have.
    out += ",\"pages\":0,\"start_word\":0,\"end_word\":0,\"words\":0,\"chapter\":";
    AddJsonString(out, Characters(book_notes::OneLine(note->chapter_title), kMaxChapterChars));
    out += ",\"text\":";
    AddJsonString(out, TextOf(*note));
    out += ",\"created_at\":" + std::to_string(row.created_at) + "}";
}

/** The next request: up to kBatch rows that are pending, from `from` on. `sent` gets their places in rows. */
inline std::string Batch(const BookNotes& book, const std::vector<Row>& rows, size_t from, std::vector<size_t>& sent) {
    sent.clear();
    std::string body = "{\"items\":[";
    for (size_t i = from; i < rows.size() && sent.size() < kBatch; ++i) {
        if (!Pending(rows[i])) continue;
        const BookNote* note = nullptr;
        if (rows[i].state != State::Removed) {
            for (const auto& item : book.notes) {
                if (item.id == rows[i].bookmark && item.added_at == rows[i].added_at) note = &item;
            }
            if (note == nullptr) continue;
        }
        if (!sent.empty()) body += ',';
        AddItem(body, rows[i], note);
        sent.push_back(i);
    }
    return sent.empty() ? std::string() : body + "]}";
}

/** The list as text. `account` names server and user: for another account nothing was sent yet. */
inline std::string Write(const std::vector<Row>& rows, const std::string& account) {
    std::string text = "CLP1 " + account + "\n";
    for (const auto& row : rows) {
        text += row.id + " " + std::to_string(row.created_at) + " " + std::to_string(row.bookmark) + " " +
                std::to_string(row.added_at) + " " + static_cast<char>(row.state) + "\n";
    }
    return text;
}
inline std::vector<Row> Read(const std::string& text, const std::string& account) {
    std::vector<Row> rows;
    size_t at = text.find('\n');
    if (at == std::string::npos || text.substr(0, at) != "CLP1 " + account) return rows;
    for (++at; at < text.size() && rows.size() < kMaxRows;) {
        const size_t end = text.find('\n', at);
        if (end == std::string::npos) break;  // cut off while it was written
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        if (line.size() < 18 || line.find_first_not_of("0123456789abcdef") != 16) continue;
        Row row;
        row.id = line.substr(0, 16);
        const char* from = line.c_str() + 16;
        char* rest = nullptr;
        row.created_at = std::strtoll(from, &rest, 10);
        from = rest;
        row.bookmark = static_cast<uint32_t>(std::strtoul(from, &rest, 10));
        from = rest;
        row.added_at = std::strtoll(from, &rest, 10);
        if (rest == from || rest[0] != ' ' || rest[1] == '\0' || rest[2] != '\0' || !std::strchr("ntsdrx", rest[1])) continue;
        row.state = static_cast<State>(rest[1]);
        rows.push_back(std::move(row));
    }
    return rows;
}

/** By its address, the only sure mark known here: a server of one's own is seen only when its address has the word too.
 * To take any server for one would show the setting to people whose server cannot use it. */
inline bool IsCrossPoint(const std::string& server) {
    std::string lower = server;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return lower.find("crosspoint") != std::string::npos;
}

}  // namespace clippings
