/* WTSAPI32.dll proxy for Tinker (placed next to Tinker.exe; see README).
 * Tinker imports only WTSRegisterSessionNotification from it, which Wine merely stubs, so this answers the same way.
 * Its real job is DllMain: Tinker acquires and releases a crypto context about 12,000 times while starting; in Wine each release
 * unloads rsaenh/ncrypt/crypt32/bcrypt and the next acquire loads them again (~20 s). One extra reference per DLL, never released,
 * makes those loads nearly free. */
#include <windows.h>
BOOL WINAPI WTSRegisterSessionNotification(HWND hwnd, DWORD flags) { (void)hwnd; (void)flags; return TRUE; }
BOOL WINAPI WTSUnRegisterSessionNotification(HWND hwnd) { (void)hwnd; return TRUE; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, void *reserved) {
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(h);
		static const char *dlls[] = { "bcrypt.dll", "ncrypt.dll", "crypt32.dll", "rsaenh.dll" };
		for (unsigned i = 0; i < sizeof dlls / sizeof *dlls; i++) LoadLibraryA(dlls[i]);       /* never freed */
	}
	return TRUE;
}
