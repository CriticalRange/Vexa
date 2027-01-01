// Which mprotect calls may keep translated code (FEX VMAProtTransition.h).
#include "../../third_party/FEX/Source/Tools/LinuxEmulation/LinuxSyscalls/VMAProtTransition.h"
#include <cstdio>

using FEX::HLE::VMATracking::NeedsCodeInvalidation;

int main() {
  int Failures = 0;
  auto Expect = [&](const char* Name, bool Want, bool OldW, bool OldX, bool NewW, bool NewX, bool Shared) {
    if (NeedsCodeInvalidation({OldW, OldX, NewW, NewX, Shared}) != Want) {
      std::printf("FAIL %s\n", Name);
      ++Failures;
    }
  };
  Expect("malloc arena grows: --- to rw-", false, false, false, true, false, false);
  Expect("RELRO: rw- to r--", false, true, false, false, false, false);
  Expect("r-x to r-x", false, false, true, false, true, false);
  Expect("JIT publishes: rw- to r-x", true, true, false, false, true, false);
  Expect("JIT publishes: rwx to r-x", true, true, true, false, true, false);
  Expect("patching starts: r-x to rwx", true, false, true, true, true, false);
  Expect("code removed: r-x to r--", true, false, true, false, false, false);
  Expect("rwx stays rwx", true, true, true, true, true, false);
  Expect("shared data", true, true, false, false, false, true);
  if (!Failures) {
    std::puts("mprotect transitions OK");
  }
  return Failures;
}
