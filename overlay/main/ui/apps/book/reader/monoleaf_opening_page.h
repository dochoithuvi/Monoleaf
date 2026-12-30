#pragma once
/**
 * @file monoleaf_opening_page.h
 * @brief Monoleaf: a book opens with the page it was left on (business/reader/monoleaf_last_page.h).
 *
 * While a book is opened its last page is shown as a picture, with the chapter, the progress and the page number that stood
 * around it. The book's own page is compared with it when it is ready, and only one that looks different is drawn again. The
 * last touch or key made in the meantime is done as soon as the book can answer it.
 *
 * UI task only, but for OpeningPageLoad().
 */
#include <cstdint>
#include <string>
#include "business/reader/book_tap_zones.h"

struct RasterImage;

/** @brief A page that is looked for on the card. */
struct OpeningPageRequest {
    std::string path;    // of the book; empty: nothing to look for
    uint64_t look = 0;   // the settings it has to be drawn with
    uint32_t turn = 0;   // tells an answer that comes too late
};

/** @brief A new reading screen waits for this book. Its last page is shown at once if it is in memory. */
void OpeningPageBegin(const std::string& path);

/** @brief The page that has to come from the card, for the task that opens the book. It is handed out once. */
OpeningPageRequest OpeningPageTakeRequest();

/** @brief Background task with a stack for the card: reads the page and has it shown. */
void OpeningPageLoad(const OpeningPageRequest& request);

/** @brief The same in a task of its own: the book itself has to wait for its font. */
void OpeningPageLoadNow();

/** @brief The page on the screen is the kept one, and the book cannot be asked for anything yet. */
bool OpeningPageShown();

/**
 * @brief ... and the Fonts or Settings sheet is over it again, where the reader left for another screen. It is touched when the
 *        book is there: until then a pane without a picture is over all of it.
 */
bool OpeningSheetShown();

/** @brief The book of that sheet is open: it can be touched. */
void OpeningSheetReady();

/** @brief The page on the screen looks exactly like this one. */
bool OpeningPageIs(const RasterImage& raster);

/** @brief The book's own page is there. @return whether the kept one was shown until now. */
bool OpeningPageEnd();

/** @brief A message takes the place of the page. */
void OpeningPageDrop();

/** @brief The panel has finished showing the kept page. From here on the reader can mean it with a touch. */
void OpeningPageSeen();

/** @brief Something the reader wants before the book can do it. The last one counts. */
void OpeningPageRemember(BookTapZoneAction action);

/** @brief A page of the open book was drawn. `keep`: all of it is in the picture of its text. */
void ReaderPageDrawn(bool keep);

/** @brief The book is closed while its page is on the screen. `copy`: the screen stays, as when the device is switched off. */
void ReaderPageKeep(bool copy = false);

/** @brief The picture of a page goes away with its screen. */
void ReaderPictureGone(RasterImage& picture);
