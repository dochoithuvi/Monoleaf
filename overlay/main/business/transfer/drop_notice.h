#pragma once

/**
 * Monoleaf Drop: called from a timer task about 1.5 s after the last file of a
 * batch was saved, with a short message such as "Received: book.epub". The UI
 * registers it and shows the message on the reader; text is only valid during
 * the call.
 */
using ApTransferReceivedHook = void (*)(const char* text);

void ApTransferSetReceivedHook(ApTransferReceivedHook hook);
