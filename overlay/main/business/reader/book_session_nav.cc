#include <new>
#include "book_session.h"

std::unique_ptr<BookSession> BookSession::CreateNavigationCursor(NavigationKind kind, int& value) const try {
    if (!open_) {
        return {};
    }
    auto cursor = std::make_unique<BookSession>();
    cursor->navigation_source_ = this;
    cursor->open_ = true;
    cursor->close_progress_queued_ = true;
    cursor->info_ = info_;
    cursor->SetFont(font_, glyph_font_);
    cursor->text_style_ = text_style_;
    cursor->vertical_writing_ = vertical_writing_;
    cursor->physical_w_ = physical_w_;
    cursor->physical_h_ = physical_h_;
    cursor->viewport_w_ = viewport_w_;
    cursor->viewport_h_ = viewport_h_;
    cursor->line_spacing_percent_ = line_spacing_percent_;
    cursor->para_gap_ = para_gap_;
    cursor->page_images_mode_ = page_images_mode_;
    cursor->reading_chapters_ = reading_chapters_;
    cursor->source_sizes_ = source_sizes_;
    if (structure_pending_ && info_.format != BookFormat::kTxt && ChapterSizesReady() && pending_structure_) {
        cursor->source_sizes_ = pending_structure_->source_sizes_;  // Monoleaf: enough for a jump to a percentage
    }
    cursor->source_chapter_count_ = source_chapter_count_;
    cursor->chapter_count_ = chapter_count_;
    cursor->chapter_index_ = chapter_index_;
    cursor->page_index_ = page_index_;
    cursor->ebook_spine_ = ebook_spine_;
    cursor->structure_pending_ = structure_pending_;
    cursor->restored_progress_x10_ = restored_progress_x10_;
    cursor->preview_toc_index_ = preview_toc_index_;
    cursor->source_preview_anchor_ = source_preview_anchor_;
    cursor->source_preview_next_ = source_preview_next_;
    cursor->source_preview_history_ = source_preview_history_;
    cursor->txt_mode_ = txt_mode_;
    cursor->txt_empty_ = txt_empty_;
    cursor->txt_as_gb18030_ = txt_as_gb18030_;
    cursor->live_preview_active_ = live_preview_active_;
    cursor->txt_preview_relayout_pending_ = txt_preview_relayout_pending_;
    cursor->chapter_preview_pending_ = chapter_preview_pending_;
    cursor->chapter_preview_anchor_ = chapter_preview_anchor_;
    cursor->chapter_relayout_pending_ = chapter_relayout_pending_;
    if (live_preview_active_) {
        cursor->live_preview_page_ = live_preview_page_;
        cursor->live_preview_byte_off_ = live_preview_byte_off_;
        cursor->live_preview_at_para_start_ = live_preview_at_para_start_;
        cursor->live_preview_next_off_ = live_preview_next_off_;
        cursor->live_preview_next_at_para_start_ = live_preview_next_at_para_start_;
        cursor->live_preview_has_next_ = live_preview_has_next_;
        cursor->live_preview_hist_ = live_preview_hist_;
    }
    if (kind == NavigationKind::kChapterDelta) {
        if (TocCount() <= 0) {
            return {};
        }
        value = std::clamp(CurrentTocIndex() + value, 0, TocCount() - 1);
    }
    if (kind == NavigationKind::kBookmark) {
        const auto& entries = bookmarks_.Entries();
        const auto found = std::find_if(entries.begin(), entries.end(), [value](const BookBookmark& entry) {
            return entry.id == static_cast<uint32_t>(value);
        });
        if (found == entries.end() || !bookmarks_.Error().empty()) {
            return {};
        }
        cursor->navigation_bookmark_ = found->start;
    }
    return cursor;
} catch (const std::bad_alloc&) {
    return {};
}

bool BookSession::PrepareNavigation(NavigationKind kind, int value, const std::atomic<bool>* cancelled,
                                    std::atomic<bool>* loading_chapter, bool page_first) {
    navigation_cancelled_ = cancelled;
    navigation_loading_chapter_ = loading_chapter;
    const auto interrupted = [&]() {
        return !navigation_source_ || navigation_source_->background_paused_.load() || (cancelled && cancelled->load());
    };
    const auto prepare = [&]() -> bool {
        if (interrupted()) {
            error_ = BookReadError::kCancelled;
            return false;
        }
        const bool progress_preview = kind == NavigationKind::kProgress && structure_pending_ && !txt_mode_ &&
                                      (value == 0 || source_sizes_);
        // Monoleaf: the pages on the card are not those of this chapter in this layout. A jump does not need them.
        const bool uncounted = !structure_pending_ && !txt_mode_ && chapter_relayout_pending_ &&
                               kind != NavigationKind::kRefresh;
        if (uncounted && kind == NavigationKind::kDelta) {
            error_ = BookReadError::kCancelled;  // turning a page does; the UI waits for them
            return false;
        }
        if (uncounted) {
            ClearLivePreview();
        }
        if (progress_preview) {
            chapter_preview_pending_ = false;  // Monoleaf: the target page is laid out with the new settings anyway
        }
        if (chapter_preview_pending_) {
            if (kind != NavigationKind::kRefresh) {
                return false;
            }
            if (structure_pending_) {
                if (!PrepareSourcePreview(chapter_preview_anchor_)) {
                    return false;
                }
                chapter_preview_pending_ = false;
            } else {
                BookPageStore preview;
                std::lock_guard<std::mutex> lock(navigation_source_->chapter_io_mu_);
                if (!preview.OpenFirstPage() ||
                    !navigation_source_->PaginateChapter(chapter_index_, preview,
                                                         navigation_source_->chapter_layout_generation_.load(),
                                                         &chapter_preview_anchor_, cancelled) ||
                    !preview.Finish()) {
                    return false;
                }
                live_preview_page_ = preview[0];
                if (!preview.Good()) {
                    error_ = preview.Error();
                    return false;
                }
                chapter_preview_pending_ = false;
            }
        }
        if (txt_preview_relayout_pending_) {
            if (!FillTxtLivePreview(live_preview_byte_off_, live_preview_at_para_start_)) {
                return false;
            }
            txt_preview_relayout_pending_ = false;
        }
        // Monoleaf: the page of a new font is not one of the pages on the card. Those belong to the old one.
        navigation_preview_ = kind == NavigationKind::kRefresh && !structure_pending_ && !txt_mode_ && live_preview_active_;
        if (!structure_pending_ && !txt_mode_ && !navigation_preview_ && !uncounted &&
            !navigation_source_->pages_.CloneReadOnly(pages_)) {
            error_ = pages_.Error();
            return false;
        }
        navigation_page_first_ = page_first && !structure_pending_ && !txt_mode_ && !page_images_mode_ &&
                                 kind != NavigationKind::kDelta;
        bool ok = true;
        switch (kind) {
            case NavigationKind::kRefresh:
                break;
            case NavigationKind::kDelta: {
                // 翻页增量有界，只读取最终目标页。
                const int direction = value > 0 ? 1 : -1;
                while (value != 0 && !interrupted()) {
                    // The page before a chapter is the last one of another: that takes all of its pages.
                    navigation_page_first_ = page_first && value == 1 && !structure_pending_ && !txt_mode_ &&
                                             !page_images_mode_;
                    const bool moved = direction > 0 ? NextPage() : PrevPage();
                    if (!moved) {
                        if (Error() != BookReadError::kNone) {
                            ok = false;
                        }
                        break;
                    }
                    value -= direction;
                }
                break;
            }
            case NavigationKind::kToc:
                ok = GoToToc(value);
                break;
            case NavigationKind::kChapterDelta:
                ok = GoToToc(value);
                break;
            case NavigationKind::kProgress:
                if (structure_pending_ && !txt_mode_ && !progress_preview) {
                    error_ = navigation_source_->Error();
                    if (error_ == BookReadError::kNone) {
                        error_ = BookReadError::kInvalidData;
                    }
                    return false;
                }
                ok = GoToReadingProgress(value);
                break;
            case NavigationKind::kBookmark:
                ok = GoToBookmarkPosition(navigation_bookmark_);
                break;
        }
        if (interrupted()) {
            error_ = BookReadError::kCancelled;
            return false;
        }
        if (!ok) {
            return false;
        }
        if (!CurrentPageData()) {
            if (error_ == BookReadError::kNone) {
                error_ = txt_mode_ ? BookReadError::kCacheIo : pages_.Error();
            }
            return false;
        }
        navigation_anchor_ = CaptureLayoutAnchor();
        if (navigation_preview_ && !navigation_uncounted_) {
            navigation_anchor_.page_count = std::max(1, navigation_source_->PageCount());
        }
        return true;
    };
    bool prepared = false;
    try {
        prepared = prepare();
    } catch (const std::bad_alloc&) {
        error_ = BookReadError::kNoMemory;
    }
    // 仅保留已物化页面；延迟回收游标不能持续占用 SD 的有限文件句柄。
    const bool closed = CloseSdHandles();
    navigation_cancelled_ = nullptr;
    navigation_loading_chapter_ = nullptr;
    if (loading_chapter) {
        loading_chapter->store(false);
    }
    return prepared && closed;
}

bool BookSession::CommitNavigation(BookSession& cursor) {
    if (cursor.navigation_source_ != this) {
        return false;
    }
    if (cursor.navigation_replaced_pages_) {
        pages_.swap(cursor.pages_);
    } else if (!structure_pending_ && !txt_mode_ && !cursor.navigation_preview_ && !pages_.TakeReadCache(cursor.pages_)) {
        return false;
    }
    source_preview_anchor_ = cursor.source_preview_anchor_;
    source_preview_next_ = cursor.source_preview_next_;
    source_preview_history_.swap(cursor.source_preview_history_);
    preview_toc_index_ = cursor.preview_toc_index_;
    restored_progress_x10_ = cursor.restored_progress_x10_;
    if (cursor.navigation_uncounted_) {
        chapter_relayout_pending_ = true;  // the reader starts the layout of the whole chapter now
        chapter_layout_failed_ = false;
    } else if (cursor.navigation_replaced_pages_) {
        chapter_relayout_pending_ = false;
        chapter_layout_failed_ = false;
    }
    chapter_index_ = cursor.chapter_index_;
    page_index_ = cursor.page_index_;
    live_preview_active_ = cursor.live_preview_active_;
    chapter_preview_pending_ = cursor.chapter_preview_pending_;
    txt_preview_relayout_pending_ = false;
    live_preview_byte_off_ = cursor.live_preview_byte_off_;
    live_preview_at_para_start_ = cursor.live_preview_at_para_start_;
    live_preview_next_off_ = cursor.live_preview_next_off_;
    live_preview_next_at_para_start_ = cursor.live_preview_next_at_para_start_;
    live_preview_has_next_ = cursor.live_preview_has_next_;
    live_preview_hist_.swap(cursor.live_preview_hist_);
    live_preview_page_.items.swap(cursor.live_preview_page_.items);
    navigation_anchor_ = cursor.navigation_anchor_;
    error_ = BookReadError::kNone;
    return true;
}
