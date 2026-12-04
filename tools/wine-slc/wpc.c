/* A stand-in wpc.dll for Wine: Vista's games ask Windows Parental Controls whether the current user may play (IWindowsParentalControls::
 * GetGamesSettings, then IWPCGamesSettings::IsBlocked). Wine's own wpc.dll only has a stub there and the games quit. This one reports
 * "no restrictions": Parental Controls are off, nothing is blocked, nothing has to be logged. */
#define COBJMACROS
#include <windows.h>
#include <stddef.h>
#include <objbase.h>
#include <initguid.h>             /* the wpcapi.h IIDs are not in libuuid: define them here */
#include <wpcapi.h>

static LONG dll_refs;
#ifdef WPC_LOG
#include <stdio.h>
static void trace(const char *what) { FILE *f = fopen("C:\\wpc.log", "a"); if (f) { fprintf(f, "%s\n", what); fclose(f); } }
#else
#define trace(x) ((void)0)
#endif
static const GUID CLSID_WPC = { 0xe77cc89b, 0x7401, 0x4c04, { 0x8c, 0xed, 0x14, 0x9d, 0xb3, 0x5a, 0xdd, 0x04 } };

/* ---- one object that is both the settings (IWPCGamesSettings) and the service (IWindowsParentalControls) ---- */
struct wpc { IWindowsParentalControlsVtbl *pv; IWPCGamesSettingsVtbl *gv; LONG ref; };

static HRESULT WINAPI p_qi(IWindowsParentalControls *i, REFIID riid, void **out) { trace("QueryInterface");
	struct wpc *w = (struct wpc *)i;
	*out = NULL;
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IWindowsParentalControlsCore) || IsEqualIID(riid, &IID_IWindowsParentalControls)) *out = &w->pv;
	else if (IsEqualIID(riid, &IID_IWPCSettings) || IsEqualIID(riid, &IID_IWPCGamesSettings)) *out = &w->gv;
	else return E_NOINTERFACE;
	InterlockedIncrement(&w->ref);
	return S_OK;
}
static ULONG WINAPI p_addref(IWindowsParentalControls *i) { return InterlockedIncrement(&((struct wpc *)i)->ref); }
static ULONG WINAPI p_release(IWindowsParentalControls *i) {
	struct wpc *w = (struct wpc *)i; LONG r = InterlockedDecrement(&w->ref);
	if (!r) { HeapFree(GetProcessHeap(), 0, w); InterlockedDecrement(&dll_refs); }
	return r;
}
static HRESULT WINAPI p_visibility(IWindowsParentalControls *i, WPCFLAG_VISIBILITY *v) { trace("GetVisibility"); (void)i; if (v) *v = WPCFLAG_WPC_HIDDEN; return S_OK; }
static HRESULT WINAPI p_user(IWindowsParentalControls *i, LPCWSTR sid, IWPCSettings **out) { trace("GetUserSettings");
	(void)sid; struct wpc *w = (struct wpc *)i; if (!out) return E_POINTER;
	*out = (IWPCSettings *)&w->gv; InterlockedIncrement(&w->ref); return S_OK;
}
static HRESULT WINAPI p_web(IWindowsParentalControls *i, LPCWSTR sid, IWPCWebSettings **out) { trace("GetWebSettings"); (void)i; (void)sid; if (out) *out = NULL; return E_NOTIMPL; }
static HRESULT WINAPI p_webinfo(IWindowsParentalControls *i, GUID *id, LPWSTR *name) { trace("GetWebFilterInfo"); (void)i; (void)id; (void)name; return E_NOTIMPL; }
static HRESULT WINAPI p_games(IWindowsParentalControls *i, LPCWSTR sid, IWPCGamesSettings **out) { trace("GetGamesSettings");
	(void)sid; struct wpc *w = (struct wpc *)i; if (!out) return E_POINTER;
	*out = (IWPCGamesSettings *)&w->gv; InterlockedIncrement(&w->ref); return S_OK;
}
static IWindowsParentalControlsVtbl pvtbl = { p_qi, p_addref, p_release, p_visibility, p_user, p_web, p_webinfo, p_games };

/* the games-settings face of the same object: its `this` points at the gv member */
#define FROM_G(i) ((struct wpc *)((char *)(i) - offsetof(struct wpc, gv)))
static HRESULT WINAPI g_qi(IWPCGamesSettings *i, REFIID riid, void **out) { return p_qi((IWindowsParentalControls *)FROM_G(i), riid, out); }
static ULONG WINAPI g_addref(IWPCGamesSettings *i) { return p_addref((IWindowsParentalControls *)FROM_G(i)); }
static ULONG WINAPI g_release(IWPCGamesSettings *i) { return p_release((IWindowsParentalControls *)FROM_G(i)); }
static HRESULT WINAPI g_logging(IWPCGamesSettings *i, BOOL *b) { trace("IsLoggingRequired"); (void)i; if (b) *b = FALSE; return S_OK; }
static HRESULT WINAPI g_time(IWPCGamesSettings *i, SYSTEMTIME *t) { trace("GetLastSettingsChangeTime"); (void)i; if (t) GetSystemTime(t); return S_OK; }
static HRESULT WINAPI g_restrictions(IWPCGamesSettings *i, DWORD *r) { trace("GetRestrictions"); (void)i; if (r) *r = WPCFLAG_NO_RESTRICTION; return S_OK; }
static HRESULT WINAPI g_blocked(IWPCGamesSettings *i, GUID id, DWORD *reasons) { trace("IsBlocked"); (void)i; (void)id; if (reasons) *reasons = 0; return E_FAIL; }      /* Hold'em treats a *failing* IsBlocked as "no restriction" and a succeeding one as "blocked" */
static IWPCGamesSettingsVtbl gvtbl = { g_qi, g_addref, g_release, g_logging, g_time, g_restrictions, g_blocked };

/* ---- the class factory ---- */
static HRESULT WINAPI f_qi(IClassFactory *i, REFIID riid, void **out) {
	if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) { *out = i; return S_OK; }
	*out = NULL; return E_NOINTERFACE;
}
static ULONG WINAPI f_ref(IClassFactory *i) { (void)i; return 2; }
static HRESULT WINAPI f_create(IClassFactory *i, IUnknown *outer, REFIID riid, void **out) { trace("CreateInstance");
	(void)i; if (outer) return CLASS_E_NOAGGREGATION;
	struct wpc *w = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *w);
	if (!w) return E_OUTOFMEMORY;
	w->pv = &pvtbl; w->gv = &gvtbl; w->ref = 1; InterlockedIncrement(&dll_refs);
	HRESULT hr = p_qi((IWindowsParentalControls *)w, riid, out);
	p_release((IWindowsParentalControls *)w);
	return hr;
}
static HRESULT WINAPI f_lock(IClassFactory *i, BOOL l) { (void)i; (void)l; return S_OK; }
static IClassFactoryVtbl fvtbl = { f_qi, f_ref, f_ref, f_create, f_lock };
static IClassFactory factory = { &fvtbl };

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out) {
	if (!IsEqualCLSID(clsid, &CLSID_WPC)) { *out = NULL; return CLASS_E_CLASSNOTAVAILABLE; }
	return f_qi(&factory, riid, out);
}
HRESULT WINAPI DllCanUnloadNow(void) { return dll_refs ? S_FALSE : S_OK; }
