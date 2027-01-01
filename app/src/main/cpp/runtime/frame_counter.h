#pragma once
#include <string>

namespace Vexa {
// The file shared with the app. VEXA_FRAMES_FILE wins over it.
void FrameCounterIn(const std::string &path);
}

// Every route that shows a frame of the game calls this once per frame.
extern "C" __attribute__((visibility("default")))
void Vexa_FrameShown();
