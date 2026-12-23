#include "ui/apps/book/shelf/book_home.h"
#include "ui/common/runtime/screen_common_nav.h"
// Monoleaf has no legacy statistics renderer.
void RenderReadingHome(){ ScreenRequestHome(); }
bool RefreshReadingHomeProgress(){ return false; }
