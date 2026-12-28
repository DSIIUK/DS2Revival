// DS2Fixes: no pause of 50 ms behind every finished loading bar ([Fixes] FastStart). GameProgress::~GameProgress (Steam 0x422F37) ends with
// Sleep(50), so that the full bar can be seen; Broken World's own version of the function no longer has the call.
#include "../common/plugin.h"

void InstallLoadingPause() {
    const DWORD at = ds2::FindUnique("6A 32 FF 15 ?? ?? ?? ?? 38 5E 28 74 ?? 38 5E 29 75 ?? E8");   // push 50; call Sleep; if (m_ForLoad && !m_LeaveProgressBarUp)
    if (!at) return;
    static const BYTE kBefore[] = {0x6A, 0x32}, kAfter[] = {0x6A, 0x00};
    ds2::PatchBytes(at, kBefore, kAfter, sizeof(kAfter), "no pause behind a finished loading bar");
}
