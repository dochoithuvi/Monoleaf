#pragma once

// Monoleaf: on-screen keyboard typing.
//
// Every key press changes the screen twice (key highlight, then its release). Those small updates counted
// towards the periodic cleaning refresh, so the whole screen flashed after a few key presses. While keys are
// being pressed, the periodic cleaning is postponed; it runs on the first screen change after typing pauses
// (for example when the keyboard closes). Page turns and explicit full refreshes are unchanged.

/** @brief Note a key press on the on-screen keyboard (UI task). */
void EpdNoteTextEntry();
