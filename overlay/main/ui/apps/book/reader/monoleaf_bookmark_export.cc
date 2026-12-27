#include "ui/apps/book/reader/monoleaf_bookmark_export.h"

#include <cstdint>
#include <new>
#include "business/reader/monoleaf_bookmark_notes.h"
#include "ui/apps/book/book_screen_priv.h"

void MonoleafExportBookmarks() {
    static uint32_t asked = UINT32_MAX;
    const auto& reader = Book_State().reader;
    if (!reader.session || !reader.session->IsOpen() || reader.session->StructurePending() ||
        asked == reader.open_token.load()) {
        return;
    }
    asked = reader.open_token.load();
    const auto& store = reader.session->BookmarkStore();
    if (!store.Error().empty() || store.Entries().empty()) {
        return;
    }
    try {
        BookNotesSave(reader.session->DescribeBookmarks(store.Entries()), true);
    } catch (const std::bad_alloc&) {
        // the next bookmark, or the next time the book is opened
    }
}
