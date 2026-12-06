# Vista Ultimate Extras games (Tinker, Hold'em) under Wine

Stand-ins and tools used by the `wayhorn-game` Wine prefix. Build with mingw (`i686-w64-mingw32-gcc`, `x86_64-w64-mingw32-gcc`):

- `slc.c` -> `slc32.dll` / `slc64.dll`: licensing stub. Every `SLGetWindowsInformationDWORD` policy answers 1. It also keeps a COM
  multithreaded apartment alive for the whole process (Windows' implicit MTA; Wine drops it after the first `CoCreateInstance`).
- `wpc.c` -> `wpc32.dll` / `wpc64.dll`: Windows Parental Controls. Hold'em quits when `IWPCGamesSettings::IsBlocked` *succeeds*, so it fails.
- `mergemui.c` -> `mergemui.exe`: copies the resources of a `.mui` file into the exe (run under Wine). Windows finds them through MUI
  redirection, Wine does not. Hold'em reads an empty GUID string and exits (`wine mergemui.exe HoldEm.exe en-US/Holdem.exe.mui`); Tinker loads empty
  strings from `SparkResource.dll` and dies with a stack overflow after ~20 s (`wine mergemui.exe SparkResource.dll en-US/SparkResource.dll.mui`).

Install: `slcNN.dll` / `wpcNN.dll` as `slc.dll` / `wpc.dll` in `system32` (64) and `syswow64` (32), set the `slc` and `wpc` DLL overrides
to `native`; Tinker also needs the real `mfc42u.dll` (32-bit, from SysWOW64 of a Vista install) in `syswow64`.

## Tinker: use the original Sep 2008 build, not the repack's Nov 2008 exe
With the repack's `Tinker.exe` / `SparkGDF.dll` (20 Nov 2008) the game opens a window, plays music and sits black: it never calls
`Direct3DCreate9`. The original files from `Windows6.0-KB954955` (6.0.6000.16748, `windows-ultimate-extras-tinker` on archive.org) render
fine under Wine. The update stores delta-compressed files: unpack it with Windows' own `expand -f:* kb.cab outdir` (in the Vista VM), then
copy `Tinker.exe`, `SparkGDF.dll`, `SparkResource.dll` (+ `mergemui.exe` with `en-US/SparkResource.dll.mui`) and the data over the install.
Tinker is single-instance (`SparkDetectPreviousVersionMutex`): a stale copy makes a new one exit silently.

## Tinker: the "error starting the video recorder" dialog
Tinker records play through Windows Media (`WMCreateWriter`); Wine's `wmvcore` cannot load the profile, so the game shows a dialog at start-up
and then carries on exactly as if the recorder were off. One byte in the original `Tinker.exe` (md5 7af61a78..., 6.0.6000.16748) skips the
dialog: file offset 0x20e28, `75` (jne) -> `eb` (jmp). Search for `e8 5d 83 00 00 84 c0 75 1c`.

Other Tinker settings used by `wayhorn-tinker.desktop` / the prefix: native `D3DX9_39.dll` for `Tinker.exe`
(`HKCU\Software\Wine\AppDefaults\Tinker.exe\DllOverrides`) and `FREETYPE_PROPERTIES=truetype:interpreter-version=35` (clipped small text).

## Tinker start-up speed and the level editor
- `tkkeep.c` builds `wtsapi32_tinker.dll`: install it as `Tinker\WTSAPI32.dll` with `HKCU\Software\Wine\AppDefaults\Tinker.exe\DllOverrides`
  `wtsapi32=native,builtin`. Tinker imports only `WTSRegisterSessionNotification` from it (Wine stubs it), and the DLL pins `rsaenh`/`ncrypt`/
  `crypt32`/`bcrypt`: Tinker creates and releases a crypto context ~12,000 times at start-up and each release made Wine unload and reload them
  (24 s to the first Direct3D call -> 1.4 s). Same override for `TinkerEditor.exe` (d3dx9_39 + wtsapi32).
- The repack's `Tinker.exe` differs from the original in 3 bytes only (it removes the "needs Vista Ultimate" check, which Wine passes anyway);
  `Tinker.dat` is identical, so the levels are the same. The editor (`TinkerEditor.exe`, `Tinker_Editor.dat`, ...) comes from the repack and is
  patched like the game (recorder dialog) at file offset 0x7286b (`75` -> `eb`).
