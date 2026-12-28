#pragma once

/**
 * @file monoleaf_bookmark_notes.h
 * @brief Monoleaf: the bookmarks of a book as text: a Markdown file on the card, and what CrossPoint Sync gets.
 *
 * The .bmk record stays the source of truth. The Markdown file is written anew at each change and read by nobody here.
 */
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

struct BookNote {
    uint32_t id = 0;            // of the bookmark in the .bmk record; used again after the newest one was removed
    uint32_t chapter = 0;       // 0-based chapter of the book file (EPUB: spine index)
    uint32_t page = 0;          // 0-based page in the chapter when it was saved; 0 also when it was not known
    int64_t added_at = 0;       // before 2020: the clock was not set
    std::string chapter_title;  // from the table of contents, may be empty
    std::string text;           // the first words of the page
};

struct BookNotes {
    std::string path, title, author;
    std::vector<BookNote> notes;  // in reading order
};

namespace book_notes {

inline constexpr int64_t kValidTime = 1577836800;  // 2020-01-01: an earlier clock was never set

/** One line of text: titles may hold line breaks. */
inline std::string OneLine(std::string text) {
    for (char& c : text) {
        if (static_cast<unsigned char>(c) < 32) c = ' ';
    }
    return text;
}

/** The longest start of text that has at most `bytes` bytes and does not cut a character. */
inline std::string Utf8Head(const std::string& text, size_t bytes) {
    if (text.size() <= bytes) return text;
    while (bytes > 0 && (static_cast<unsigned char>(text[bytes]) & 0xC0) == 0x80) --bytes;
    return text.substr(0, bytes);
}

/** File name for a book below `books`: its own name, after the folders it is in, so two books never share a file. */
inline std::string FileName(const std::string& path, const std::string& books) {
    std::string name = path.compare(0, books.size() + 1, books + "/") == 0 ? path.substr(books.size() + 1) : path;
    for (size_t at = 0; (at = name.find('/', at)) != std::string::npos; at += 3) name.replace(at, 1, " - ");
    constexpr size_t kMaxBytes = 200;
    if (name.size() > kMaxBytes) {
        uint32_t hash = 2166136261u;
        for (const char c : name) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
        char tail[12];
        std::snprintf(tail, sizeof(tail), "~%08x", static_cast<unsigned>(hash));
        name = Utf8Head(name, kMaxBytes) + tail;
    }
    return name + ".md";
}

/** The file, piece by piece: sink(const std::string&) returns false to stop. */
template <class Sink>
bool Markdown(const BookNotes& book, Sink&& sink) {
    std::string text = "# " + OneLine(book.title) + "\n";
    if (!book.author.empty()) text += "\n" + OneLine(book.author) + "\n";
    if (!sink(text)) return false;
    std::string last;
    for (const auto& note : book.notes) {
        std::string chapter = note.chapter_title.empty() ? "Chapter " + std::to_string(note.chapter + 1)
                                                         : OneLine(note.chapter_title);
        text = "\n";
        if (chapter != last) {
            text += "## " + chapter + "\n\n";
            last = std::move(chapter);
        }
        std::string where;
        if (note.page > 0) where = "Page " + std::to_string(note.page + 1);
        const time_t when = static_cast<time_t>(note.added_at);
        struct tm local{};
        char date[32];
        if (note.added_at > kValidTime && localtime_r(&when, &local) &&
            std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local) > 0) {
            where += (where.empty() ? "" : " · ") + std::string(date);
        }
        if (!where.empty()) text += where + "\n\n";
        text += "> ";
        for (const char c : note.text) {
            text += c;
            if (c == '\n') text += "> ";
        }
        text += "\n";
        if (!sink(text)) return false;
    }
    return true;
}

}  // namespace book_notes

/**
 * @brief Write the Markdown file of a book on the Storage worker, or remove it when no bookmark is left. Any thread.
 * @param only_if_missing leave a file that is there as it is
 */
void BookNotesSave(BookNotes book, bool only_if_missing = false);
