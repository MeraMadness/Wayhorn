/* A stand-in slc.dll for Wine: the Vista games ask the licensing service whether a game is enabled for this edition
 * (SLGetWindowsInformationDWORD "Shell-InBoxGames-...-EnableGame"). Wine's own slc.dll returns success without writing
 * the answer, so the games read whatever was on the stack. Here every such policy is simply 1 (enabled). */
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <wchar.h>

/* The games call CoCreateInstance (Parental Controls, Game Explorer) without ever calling CoInitialize: Windows keeps an implicit
 * multithreaded apartment for them, Wine drops it after the first call and the second one fails ("apartment not initialised").
 * A thread that holds an MTA for the life of the process gives them the same behaviour. */
static DWORD WINAPI hold_mta(void *p) {
	(void)p;
	if (SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) Sleep(INFINITE);
	return 0;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, void *reserved) {
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) { DisableThreadLibraryCalls(h); HANDLE t = CreateThread(NULL, 0, hold_mta, NULL, 0, NULL); if (t) CloseHandle(t); }
	return TRUE;
}

__declspec(dllexport) HRESULT WINAPI SLGetWindowsInformationDWORD(PCWSTR name, DWORD *value) {
#ifdef SLC_LOG
	{ FILE *f = fopen("C:\\slc.log", "a"); if (f) { fprintf(f, "%ls\n", name ? name : L"(null)"); fclose(f); } }
#endif
	if (value) *value = 1;
	return S_OK;
}
