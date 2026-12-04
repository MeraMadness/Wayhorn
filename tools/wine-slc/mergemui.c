/* mergemui.exe <target.exe> <resource.mui>: copies the language resources (strings, dialogs, menus, ...) of a Vista .mui file into the
 * executable itself. Windows finds them through MUI redirection; Wine does not, so games such as Hold'em read an empty string and quit.
 * Run it under Wine:  wine mergemui.exe HoldEm.exe en-US/Holdem.exe.mui */
#include <windows.h>
#include <stdio.h>

static HANDLE upd; static HMODULE mui; static int copied, failed;

static BOOL CALLBACK on_lang(HMODULE m, LPCWSTR type, LPCWSTR name, WORD lang, LONG_PTR p) {
	(void)p;
	HRSRC r = FindResourceExW(m, type, name, lang);
	if (!r) return TRUE;
	HGLOBAL g = LoadResource(m, r); void *d = g ? LockResource(g) : NULL; DWORD sz = SizeofResource(m, r);
	if (d && UpdateResourceW(upd, type, name, lang, d, sz)) copied++; else failed++;
	return TRUE;
}
static BOOL CALLBACK on_name(HMODULE m, LPCWSTR type, LPWSTR name, LONG_PTR p) { return EnumResourceLanguagesW(m, type, name, on_lang, p); }
static BOOL CALLBACK on_type(HMODULE m, LPWSTR type, LONG_PTR p) {
	if (IS_INTRESOURCE(type) && (ULONG_PTR)type == (ULONG_PTR)RT_VERSION) return TRUE;      /* the exe keeps its own version info */
	if (!IS_INTRESOURCE(type) && !lstrcmpiW(type, L"MUI")) return TRUE;                      /* and the MUI marker stays out */
	return EnumResourceNamesW(m, type, on_name, p);
}

int wmain(int argc, wchar_t **argv) {
	if (argc < 3) { fprintf(stderr, "usage: mergemui target.exe resource.mui\n"); return 2; }
	mui = LoadLibraryExW(argv[2], NULL, LOAD_LIBRARY_AS_DATAFILE);
	if (!mui) { fprintf(stderr, "cannot open the .mui file\n"); return 1; }
	upd = BeginUpdateResourceW(argv[1], FALSE);
	if (!upd) { fprintf(stderr, "cannot update the exe\n"); return 1; }
	EnumResourceTypesW(mui, on_type, 0);
	if (!EndUpdateResourceW(upd, FALSE)) { fprintf(stderr, "cannot write the exe\n"); return 1; }
	printf("merged %d resources (%d failed)\n", copied, failed);
	return failed ? 1 : 0;
}
