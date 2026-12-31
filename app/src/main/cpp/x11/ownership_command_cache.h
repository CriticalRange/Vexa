#pragma once
namespace Vexa::X11 {
// A recorded command's first-use layout is immutable. The caller commits image
// initialization only after a successful queue submit, and waits for completion
// before reuse. This policy never authorizes simultaneous command-buffer use.
struct OwnershipCommandCache {
  bool acquireValid = false, acquireInitialized = false;
  bool releaseValid = false, releaseUnormInitialized = false;
  bool Reusable(bool acquire, bool initialized, bool unormInitialized) const {
    return acquire ? acquireValid && acquireInitialized == initialized
                   : releaseValid && releaseUnormInitialized == unormInitialized;
  }
  void Invalidate(bool acquire) {
    if (acquire) acquireValid = false;
    else releaseValid = false;
  }
  void Recorded(bool acquire, bool initialized, bool unormInitialized) {
    if (acquire) { acquireValid = true; acquireInitialized = initialized; }
    else { releaseValid = true; releaseUnormInitialized = unormInitialized; }
  }
};
}
