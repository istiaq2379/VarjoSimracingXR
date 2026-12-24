#pragma once

// Characters typed into the bench's mirror window (WM_CHAR), so the calibration keys work
// when that window has focus and not only the console. Fixed size, no allocation; a key
// typed while the queue is full is dropped. Single thread: the window's message pump and
// the frame loop run on the main thread.
void pushKeyChar(char c);
bool popKeyChar(char& c);
