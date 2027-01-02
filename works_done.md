# Lumen development log

## Phase 1 — Win32 foundation

### Specification and environment review

- Read `Master_Prompt.md` in full. This turn is scoped to Phase 1 and ends at its confirmation checkpoint.
- The workspace initially contained only `Master_Prompt.md`. No project or parent `AGENTS.md` was found.
- The development machine reports x64 Windows 11 26H2, build 26300.10075, with Explorer running. The target 22H2, 23H2 and 24H2 builds require separate compatibility tests.
- MSVC, the Windows SDK and Git were absent from `PATH` and their usual install locations. WMI hardware queries were denied. Started acquiring workspace-local Microsoft build tools to verify the release build.
- Phase 1 uses physical CPU cores and installed RAM for first-run profile selection. Adapter discovery belongs to Phase 4. The app icon is generated with GDI, and the resource file carries the manifest, settings dialog and version metadata.

### Implementation progress

- Added the Windows manifest, version resource, x64/x86 build entry point and post-link executable size and import gates.
- Added serialized single-instance startup and command forwarding, an Explorer-recoverable notification icon, the tray command menu and a settings dialog that is destroyed when closed.
- Added portable Unicode `lumen.ini` settings with the roaming AppData fallback, first-run profiles, and opt-in Windows startup. Startup sets the required per-executable Windows GPU preference without loading GPU libraries. The settings dialog exposes registry cleanup.
- The first build attempt reported that `cl.exe` was missing. Acquired MSVC v143 (14.44) and Windows SDK 10.0.22621 build components in the ignored `.lumen-toolchain` folder. Used byte ranges to recover the SDK files after interrupted transfers. The first compile passed, and linking succeeded after adding the missing Microsoft `OLDNAMES.lib` to the local toolchain.

### Verification — 2026-12-06

| Check | Result |
| --- | --- |
| x64 release build using `build.bat x64` | Passed with `/W4 /WX`, `/MT` and `/LTCG`. `lumen.exe` is **156,672 bytes**. |
| PE resources and headers | Windows GUI subsystem, x64 machine type, version `0.1.0`. Extracted manifest matches the source XML. |
| `dumpbin /imports` | Only `KERNEL32.dll`, `USER32.dll`, `GDI32.dll`, `SHELL32.dll` and `ADVAPI32.dll`. No networking or GPU DLL imports. The full report is in `build/x64/imports.txt`. |
| Single instance and commands | Tray-only startup, second launch opening the existing instance's settings, `--settings`, `--pause`, `--resume`, `--exit`, and invalid-argument handling passed. |
| Tray and dialog lifecycle | Explorer reported the registered icon. The `TaskbarCreated` handler and synthetic single and double-click callbacks passed. Closing settings destroyed the dialog HWND. |
| File settings | Profile, FPS and mute persisted in a UTF-16 INI. Restart reloaded the settings without changing its write time. A read-only local INI redirected writes to `AppData\Roaming\Lumen` under an isolated test profile. |
| Registry | The startup power-saving GPU preference, the opt-in Run value for a quoted path containing spaces, and removal of both values passed. The smoke test cleaned up its test values. |
| Runtime modules | Windows module enumeration with settings open found no `d3d11.dll`, `dxgi.dll`, `dxcore.dll` or `d3d12.dll` in Lumen. |

### Phase 1 checkpoint

Phase 1 is complete. The executable is in `build/x64/lumen.exe`. To rebuild, run `build.bat x64` from the x64 VS 2022 developer prompt with the C++ desktop tools and a Windows SDK installed. The settings dialog in this phase exposes profile, mute, Windows startup and registry cleanup. The tray enables Next wallpaper when the library is available in a later phase.

Short manual checklist:

1. Launch `build\x64\lumen.exe`. Find the Lumen icon in the tray or overflow. Hover for Idle, click once for Paused, and double-click for settings.
2. Open the tray menu. Check the performance profile submenu and change a profile. Close settings, then launch `lumen.exe --settings` to reopen it in the same process.
3. Toggle Start with Windows and use Remove Lumen's registry entries to clear it and the current executable's GPU preference. Exit from the tray or with `lumen.exe --exit`.

Physical tray gestures, an actual Explorer restart, and Windows 11 22H2, 23H2 and 24H2 compatibility remain to be checked. Playback resource budgets, Task Manager GPU activity during playback and the x86 release are later checkpoints. Phase 2 begins after `next` confirmation.

## Phase 2 — Desktop attachment

### Desktop inspection and decisions

- Confirmed the current desktop has one 1920×1080 monitor at 125% scaling. The raised `Progman` hosts `SHELLDLL_DefView`. Sending `0x052C` with `wParam=0xD` and `lParam=1` created a visible wallpaper `WorkerW` beneath the icon view.
- Phase 2 uses a dark indigo GDI fill. Pause reveals the existing wallpaper. Resume attempts attachment again. The saved static wallpaper and desktop icon preferences are left alone.
- The raised path will use a layered `Progman` child between the icon view and `WorkerW`. The classic path will use the shell-owned `WorkerW` behind the top-level icon host. Attachment will fail closed if shell ownership, window ordering or monitor coverage cannot be established.

### Implementation progress

- Added shell-owned host discovery, the bounded `Progman` handshake, and one borderless GDI surface for each enumerated monitor. Each window is reparented while hidden, positioned in parent-client coordinates, and checked against the monitor's screen rectangle before it is shown.
- Wired startup, pause, resume and shutdown into the controller. Display and DPI messages and `TaskbarCreated` queue a rebuild on the message loop. Attachment failures leave Explorer's wallpaper visible and surface a notice in settings.
- The first link found the Phase 1 executable still running. Closed it with its `--exit` command and linked an x64 build of 161,792 bytes. The first interactive check confirmed raised Z-order, physical bounds, Per-Monitor V2 awareness and the GDI fill at 125% scaling. The test needed `PrintWindow`'s client-area flag and a synchronous DPI message because that message carries a rectangle pointer.

### Verification — 2026-12-06

| Check | Result |
| --- | --- |
| Final x64 release build | Passed with `/W4 /WX`, `/MT` and `/LTCG`. `lumen.exe` is **161,792 bytes**. `dumpbin /imports` passed the networking import gate. |
| Live raised desktop | On Windows 11 26H2, one layered, borderless GDI child matched the 1920×1080 monitor at 125% scaling. Its Z-order was immediately below the icon view and above the wallpaper `WorkerW`. The controller retained Per-Monitor V2 DPI awareness. |
| Composited wallpaper | With the desktop exposed, all 108 sampled points changed from the original wallpaper to indigo and returned to their original colors on pause. Resume restored the test window, and exit removed it. The saved wallpaper and icon visibility settings matched the originals. |
| Synthetic shell and display events | `TaskbarCreated`, `WM_DISPLAYCHANGE` and `WM_DPICHANGED` triggered fresh attachment. |
| Classic and raised layout fixtures | Both passed on the fixture's private Win32 desktop. Each checked two synthetic monitor rectangles at negative screen coordinates and rejected a rectangle outside the parent. The fixture did not switch the visible desktop. |
| Phase 1 regression suite | All checks passed. Runtime module enumeration, with the desktop surface and settings active, found no `d3d11.dll`, `dxgi.dll`, `dxcore.dll` or `d3d12.dll`. |

### Phase 2 checkpoint

Phase 2 is complete. The build remains at `build/x64/lumen.exe`. The workspace-local test files are `.lumen-phase2-smoke.py` and `.lumen-phase2-layout-test.cpp`.

Short manual checklist:

1. Start Lumen and show the desktop. Look for the solid indigo background and check that desktop icons remain usable if enabled.
2. Pause from the tray to see the original background. Resume to see the test background again.
3. Exit from the tray or with `lumen.exe --exit`. Confirm the original wallpaper is visible.

Physical multi-monitor testing, a real Explorer restart and testing on Windows 11 22H2, 23H2 and 24H2 are pending. Phase 3 begins after `next` confirmation.

## Phase 3 — CPU playback

### Design and environment

- The software path will use the Windows H.264 decoder through a local byte-stream Source Reader, with hardware transforms, DXVA, audio and Source Reader video processing disabled. Media Foundation will load on demand so missing MF components can be reported in settings.
- The controller will pace decoded samples on a worker with an interruptible waitable timer. One NV12 sample will supply all monitors. The renderer will reuse DIBs for equally sized monitors and scale Lite frames before presentation.
- The existing dialog will offer a local MP4 picker, fit, FPS and Lite controls. With no playable frame, Windows' static wallpaper remains available. A manual pause with a frame freezes it and stops the playback clock.
- The workspace SDK has the Media Foundation headers. Acquiring the small set of Microsoft import libraries needed for verification. The local `mfplat.dll` lists GPU DLLs among its dependencies, so a live playback module check is required in addition to inspecting Lumen's import table.

### Implementation progress

- Retrieved and verified the Microsoft SDK import libraries. Added the on-demand CPU Source Reader, NV12 buffer handling, and per-resolution DIB rendering with fit and Lite controls.
- Added one decoder worker, a waitable-timer frame clock, FPS slot selection before color conversion, loop seeking and a freeze-on-pause path. Integrated first-frame attachment and error fallback into the desktop controller.
- Added persisted MP4 selection and native fit, FPS and resolution controls. The dialog identifies CPU playback as video-only.
- The first successful x64 build measured 246,784 bytes. The interactive 1080p smoke test found no GPU modules in Lumen, crossed two loops in 8.3 seconds, held a frame on pause, and handled missing and corrupt MP4 files. The initial synthetic 15 FPS / 50% Lite run measured 2.897% host CPU and 149,422,080 bytes private working set. A three-second paused sample measured 0.000% CPU at the same working set. These initial results exceed the resource budgets. Decoder buffering and conversion tuning is in progress.
- The SSE2 contiguous conversion path and low-latency decoding first built at 248,320 bytes. After refining Lite fit geometry, the 248,832-byte two-worker build reduced the measured 15 FPS / 50% Lite working set to 42,471,424 bytes. At 30 FPS / 100%, the six-second sample measured 2.392% host CPU and 39,702,528 bytes private working set. Tested one decoder worker and event-driven working-set trimming next.
- The one-worker build measured 35,737,600 bytes private working set at 30 FPS / 100%. The paused sample fell to 114,688 bytes at 0.000% host CPU with the last frame retained. Its 60 FPS cap test delivered only 48.736 frame notifications/s. Adjusted the clock to budget time for conversion before the deadline and confined process EcoQoS to the Eco profile before retesting.

### Verification — 2026-12-06

| Check | Result |
| --- | --- |
| Final x64 release build | Passed with `/W4 /WX`, `/MT` and `/LTCG`. `lumen.exe` is **248,832 bytes**. The import report lists seven Windows DLLs and passed the networking import gate. Media Foundation is loaded on demand. |
| Playback and loop | The 1920×1080 H.264 fixture played on the raised desktop. Two loop boundaries were observed during 8.3 seconds of pixel samples with no blank sample. Pause held the exact sampled frame. Resume reused the desktop surface. |
| FPS caps | On the separate 640×360 60 FPS fixture, the worker delivered 14.714, 23.377, 28.925 and 56.619 frame notifications/s for the 15, 24, 30 and 60 caps, respectively. These are worker notifications measured over roughly three seconds each. |
| Renderer | The four fit geometries passed a source/target aspect test. Sampled SSE2 RGB results were within three 8-bit channel values of scalar BT.601 and BT.709 results. The app persisted and replayed Fit, 15 FPS and 50% Lite. |
| GPU modules | Live process enumeration found no `d3d11.dll`, `d3d12.dll`, `d3d9.dll`, `dxgi.dll` or `dxcore.dll` in tested CPU playback, including after the native file picker was used. |
| File picker and failures | Native picker selection and Clear updated the Unicode INI. Missing and corrupt MP4s showed notices, created no wallpaper window, and preserved the static wallpaper. Exit removed active wallpaper surfaces. |
| Regressions | Phase 1 smoke tests and the Phase 2 private-desktop layout fixtures passed on the final build. |

The resource samples use Windows process CPU time divided by elapsed time and 16 logical processors, and `PROCESS_MEMORY_COUNTERS_EX2.PrivateWorkingSetSize` for resident private memory. Tests ran on the i7-13620H development machine with Windows 11 26H2 and one 1920×1080 monitor at 125% scaling. The settings window was closed for resource measurements. The first clip is a synthetic high-detail four-second file of 5,593,840 bytes, about 11.19 Mbps including the container. The second is a synthetic smooth four-second file of 1,280,820 bytes, about 2.56 Mbps including the container. Neither clip is bundled with the executable.

| Source and setting | Host CPU | Private working set | Sample |
| --- | ---: | ---: | ---: |
| High detail, 30 FPS / 100% | 1.758% | 35,758,080 bytes | 6 s |
| Smooth, 30 FPS / 100% | 1.725% | 34,406,400 bytes | 6 s |
| High detail, 15 FPS / 50% | 1.676% | 40,681,472 bytes | 6 s |
| Smooth, 15 FPS / 50% | 1.595% | 39,624,704 bytes | 6 s |
| High detail, manually paused | 0.000% | 118,784 bytes | 3 s |
| Smooth, manually paused | 0.000% | 122,880 bytes | 3 s |

The smooth clip met the 35 MB private working-set budget at 30 FPS and full resolution. The high-detail and Lite samples exceeded that limit. Both clips exceeded the 1% playing CPU target. The pause samples met the resident-memory and sampled CPU targets, after trimming the working set while preserving decoder state and the last frame.

### Phase 3 checkpoint

The CPU playback checkpoint is complete. Playback resource tuning remains open. The executable is at `build/x64/lumen.exe`. The test clips and fixtures are local development artifacts.

1. Launch `lumen.exe --settings`, choose **Change**, and select a local H.264 MP4. Show the desktop and observe a loop behind the icons.
2. Try the fit, FPS and Lite controls. Pause and confirm the last frame holds, then resume.
3. Use **Clear** or exit Lumen and confirm Windows displays the static wallpaper again.

Physical multi-monitor playback, the low-end PC performance target, RTX 3050 activity in Task Manager, a 24-hour soak, x86 and target Windows builds remain unverified. Phase 4 begins after `next` confirmation.

## Phase 4 — Integrated GPU and Auto tuning

### Design and environment

- Win32 display descriptions identified Intel UHD Graphics and an NVIDIA GeForce RTX 4050 Laptop GPU on this host. The Intel adapter drives the current desktop. The target RTX 3050 still needs an acceptance test on that hardware.
- GPU libraries will load only for an explicit integrated-GPU request or a sustained Auto escalation. The safety gate will require an allowlisted hardware descriptor and verified integrated output routing before creating a device.
- The frame server will use the selected adapter's DXGI manager and a composition swap chain for each desktop child. Playback will require observed video-decode activity for this process on the selected adapter. An unavailable counter, incompatible display route or failed decode will retain CPU playback.
- Auto will begin on CPU, apply a resolution reduction before probing the GPU, and reduce the FPS cap if the GPU cannot take over. Cached per-video limits will be tied to the source file and the manually chosen playback settings.

### Implementation progress

- Added descriptor selection, DXCore classification, an output routing check and explicit `D3D_DRIVER_TYPE_UNKNOWN` device creation. The DLL import gate now checks GPU DLLs as well as networking DLLs.
- Built the frame server and swap chains with DirectComposition on the approved adapter. Added active engine, engine selection, mute and native volume controls, device recovery and CPU fallback.
- Added sustained CPU frame-cost and late-frame tracking, stepwise tuning with per-video INI persistence, and a 60-second promotion cooldown. Auto retains its CPU start.
- The first linked x64 build was 271,360 bytes. The first live attempt fell back because WDDM process-node counters returned `STATUS_INVALID_PARAMETER` before a GPU context existed. A diagnostic probe found the Intel video-decode node. Sampling after the context was active verified the hardware decoder, playback and pause/resume on Intel UHD Graphics.
- Windows retained graphics DLLs after the live switch back to CPU. Added a clean single-instance relaunch for explicit CPU-only selection when GPU DLLs remain resident after teardown. The saved settings and manual pause state are carried into the relaunch.
- At 275,456 bytes, live testing sampled Intel-composited desktop pixels and found three active WDDM engine counters for Lumen, all on the approved Intel LUID. Explicit CPU-only selection handed off to a fresh process without Direct3D, DXGI or DXCore modules.
- A fresh CPU settings run occasionally loaded `dcomp.dll` by itself. Removing the native trackbar and toolbox dependency produced builds of 276,480 and then 277,504 bytes, but the module still appeared. A loader stack from a disposable build identified `macos-minimize-animation_3.2.2_517891.dll` calling `dwmapi.dll`, which loaded `dcomp.dll` asynchronously after the native dialog opened. The release settings controls draw with USER32/GDI. The external customization stays in place.

### Verified on the release build

| Check | Result |
| --- | --- |
| x64 release and imports | Build passed at **277,504 bytes** with `/W4 /WX`, `/MT` and `/LTCG`. The GPU and networking import gates both passed. |
| Intel hardware decode | Windows process-node time advanced on the approved Intel video-decode engine. Three active Lumen WDDM engine instances were sampled and all used the Intel adapter LUID. The laptop's NVIDIA RTX 4050 had no active engine instance attributed to Lumen in this sample. |
| Visible integrated playback | An interactive run changed sampled composited desktop pixels through the Intel swap chain. Pause and resume succeeded. The release run persisted a keyboard volume change while muted. |
| Explicit CPU-only and Auto CPU start | Both fresh paths played with no Direct3D, DXGI or DXCore DLLs and zero active WDDM GPU engine counters for Lumen. Auto stayed on CPU for nine seconds on the unstressed test clip. Selecting CPU only after Intel playback handed off to a fresh process with the required DLLs absent. |
| Rejected GPU output | The live fallback fixture verified hardware decoding, rejected the deliberately missing desktop targets, and recovered to CPU playback with a fallback notice. |
| Whitelist and tuning policy | Tests covered NVIDIA and software rejection, large dedicated-memory rejection, DXCore disagreement, Arc/Xe MAX and ambiguous AMD heuristic exclusions, the three- and five-second gates, 60→30→24→15 FPS progression and per-video persistence. |
| Integrated resource sample | On the i7-13620H with the same synthetic 2.56 Mbps 1080p30 clip used in Phase 3, a six-second Intel playback sample with settings closed measured **0.472% host CPU** and **30,224,384 bytes private working set**. |

### Controlled Auto integration and regressions

- A disposable build substituted a controlled frame cost of 90% of the frame interval for the measured cost. Auto started on CPU at 100%, reduced to 75% after 3.09 seconds, verified and presented on Intel 5.64 seconds after the reduction, and saved the resulting 75% and Integrated engine to that file's INI cache. The release build measures actual frame costs.
- The Phase 1 tray and settings tests passed on the release build. The Phase 3 CPU loop, pause, fit, Lite, file failure and exit regressions passed. The six-second CPU regression on the smooth clip measured 1.855% host CPU and 34,504,704 bytes private working set at 30 FPS and 100% resolution. The CPU playback target remains open.
- The fallback path released its GPU objects. Windows may retain runtime DLLs from an attempted integrated session. Explicit CPU-only selection starts a clean process when Direct3D, DXGI or DXCore remains resident. The separate desktop animation hook can load `dcomp.dll` even in a clean process. CPU-only and Auto CPU measurements found zero active GPU engine counters for Lumen with that customization enabled.

### Phase 4 checkpoint

Phase 4 is complete. The executable is at `build/x64/lumen.exe`.

1. Start Lumen with `--settings` and choose a local H.264 MP4. In Auto, check that the active engine starts as CPU only.
2. If the Integrated GPU option is enabled, select it and check that the active engine shows an integrated adapter name. Pause, resume and try the volume control with a muted or familiar video.
3. Choose CPU only. If Windows kept the GPU runtimes resident, settings reopen after the clean handoff. Check that playback reports CPU only.

The RTX 3050 power-state check, physical device-loss recovery, audible audio, physical multi-monitor GPU playback, the three target Windows versions and x86 remain unverified. Phase 5 begins after `next` confirmation.

## Phase 5 — Smart pause and deep idle

### Design and environment

- Manual pause and automatic reasons are independent. Full-monitor coverage is computed in physical screen coordinates by combining eligible top-level window rectangles. A covered output keeps its last presentation while uncovered outputs continue.
- Windows foreground, window, power and session notifications drive reevaluation. The most restrictive active power policy wins. Deep idle is a one-shot transition after 60 seconds with all output paused, and it retains the rendered frame while releasing media resources.
- The interactive account's `Win32_ProcessStartTrace` subscription returned `Access denied`. The application will try the native subscription only when the list is configured, with desktop-event and process-exit notifications available when Windows denies it.
- Explorer's broadcast will recreate the tray icon and wallpaper surfaces. CPU reattachment can reuse the last DIB and current playback clock.

### Implementation progress

- Added event-driven rule evaluation, the native Smart pause controls, per-monitor presentation masking, battery frame caps and decoder release/resume on deep idle. Explorer reattachment reuses the CPU frame and retargets the existing GPU composition chain.
- The first successful release build was 300,032 bytes and passed the import gates. The native rule fixture passed region union and gap checks, independent monitor rectangles, power and session priority, and process-name matching.
- The first live run started paused because the existing windows already covered the development desktop. The coverage test now briefly exposes the desktop for a controlled tiled-window check. The longer decoder tests use their own rule settings so they do not require minimizing open windows for a minute.
- The live two-window test paused only when the second tile completed coverage and resumed when half was uncovered. The rule controls persisted a listed executable, paused for the already-running headless test app, and resumed when its registered process-exit wait fired. Simulated lock and remote messages confirmed that manual pause remained independent.
- The CPU decoder entered deep idle after 60.07 seconds in the live timer check. The sampled video pixel held while idle, including after rebuilding the wallpaper window on a synthetic `TaskbarCreated` broadcast. Resume decoded new frames on the rebuilt surface. The live decoder cap fixture also applied and cleared the 15 FPS cap during playback.
- Intel playback entered deep idle after 60.09 seconds, retained its desktop surface, rebuilt its wallpaper window on `TaskbarCreated` and resumed on Intel after decoder release. The timed CPU and Intel checks used the 300,032-byte build. The final build also passed a CPU fixture that replaced the paused MP4 with a lower-resolution clip after deep idle and verified that playback rebuilt its scaling data on resume.
- The final x64 release is **300,544 bytes**. The import gates passed. A foreground borderless fullscreen window activated the Gaming rule with Desktop covered disabled.
- The tray, CPU playback and Intel smoke suites passed on the final build. The CPU tests covered looping, held frames, the 15 FPS cap, Fit, Lite, bad files and wallpaper restoration. The Intel test verified hardware decoding, pause and resume, muted volume persistence and a handoff to a clean CPU-only process without Direct3D, DXGI or DXCore loaded.
- In the final CPU regression on the synthetic 1080p30 clip, 30 FPS at 100% output measured 2.995% host CPU and 34,922,496 bytes private working set. A three-second pause sampled 0.000% host CPU and 106,496 bytes private working set after the pause transition trimmed the working set. These short samples cover this host and clip. The CPU playback target remains open.

### Phase 5 checkpoint

The Phase 5 implementation and available host checks are complete. The executable is at `build/x64/lumen.exe`.

1. Play a local H.264 MP4. With Desktop covered enabled, cover one monitor with tiled windows and expose part of it again. Check that its wallpaper pauses and resumes. With multiple monitors, check that an uncovered monitor continues playing.
2. With Gaming enabled, bring a borderless fullscreen window to the foreground. Add a local executable to the app list and check that playback resumes when that app exits.
3. Unplug AC and exercise both battery dropdowns, then test screen off, session lock and an actual Remote Desktop session.
4. Pause for 60 seconds and confirm that the last frame stays visible. Resume and check that motion returns. Restart Explorer and check that the tray icon and wallpaper reappear.

The session and power fixtures supplied notifications without changing the physical host state. Real battery and lid transitions, lock and RDP, a full Explorer process restart and a physical multi-monitor run remain unverified. Windows denied the process-start subscription in this account. Events from visible windows and settings changes still detect listed apps. A newly started windowless app is detected on the next reevaluation, while an observed app's exit can be detected immediately. Phase 6 begins after `next` confirmation.

## Phase 6 — Midnight Graphite settings and library

### Design and environment

- The DPI-scaled GDI settings window will use a single page, released on close. Per-monitor video assignment belongs to Phase 7.
- The existing active path will appear in the library without an immediate INI rewrite. The library will store up to 64 paths and cache only the visible previews in memory.
- Thumbnail retrieval will use `IShellItemImageFactory` for Shell cache hits. Cache misses will use the existing CPU-only decoder so fresh previews cannot select a discrete GPU through a Shell video extractor. Both operations will run off the UI thread.

### Implementation progress

- Added bounded Unicode path storage, migration from the existing playback setting and on-demand thumbnail generation. The thumbnail worker owns its file paths and GDI objects across cancellation. A settings close can release its previews immediately.
- Added the shared native file-drop handler for settings and the tray drop target.
- Built the owner-drawn settings page, replaced the separate Smart pause dialog with inline controls and connected wallpaper selection, removal and the tray's Next wallpaper action. The first successful x64 release was **324,608 bytes** and passed the networking and GPU import gates.
- The first interactive check passed the 125% DPI geometry, dark palette, visible preview, active thumbnail border and loaded-module check. It also passed legacy path migration, switching, missing-file handling and keyboard removal. The keyboard traversal harness needed an explicit foreground activation and will be rerun.
- The **325,120-byte** build passed physical keyboard navigation, a keyboard dropdown selection and a physical File Explorer drop into the settings window. Ten open/close cycles returned to 30 GDI and 26 USER objects. The tray investigation found that Explorer can run the file window outside the shell process and returns an off-screen icon rectangle for a hidden notification icon.
- The **325,632-byte** build passed physical Explorer drops on both settings and the visible tray icon. The tray target tracks the native icon rectangle during the OLE drag. The host uses an auto-hidden taskbar. The test briefly exposed the desktop and restored the open windows afterward.

### Phase 6 checkpoint

The x64 release at `build/x64/lumen.exe` is **325,632 bytes**. The import checks passed. The settings capture is at `build/phase6-settings.png`.

- On Windows 11 at 125% DPI, the GDI client measured 650 × 880 pixels. The settings check sampled the theme colors, a rendered video thumbnail and the active tile border. The CPU-only process had no Direct3D, DXGI or DXCore modules loaded during that check.
- Live checks passed for the file picker, Explorer drops into settings and onto the visible tray icon, library paging, legacy migration, selection, missing files, keyboard removal, Tab navigation, Fit selection and persisted playback and rule controls. The final ten-cycle resource sample returned to **34 GDI and 27 USER objects** after closing settings.
- The tray and config smoke tests passed, including a read-only portable INI falling back to roaming AppData. Live Intel playback, pause and resume, muted volume persistence and the clean Intel-to-CPU handoff passed. Adapter routing measurements for this host are recorded in Phase 4.
- The CPU smoke suite measured two loop boundaries with no blank sample and verified retained frames on pause, resumption, Fit, the active 15 FPS cap and 50% Lite output, and wallpaper restoration after exit or file errors. Tiled coverage and borderless gaming passed with the final build.
- In the final short sample with settings closed and a synthetic 1080p30 clip, CPU playback at 30 FPS and 100% output used **3.287% host CPU** and **35,143,680 bytes private working set**. With the 15 FPS cap at 50% output, it used **2.832%** and **41,644,032 bytes**. A three-second pause sampled **0.000% host CPU** and **122,880 bytes** after the working-set trim. The playing CPU and private working set budgets remain open for Phase 7.

1. Open settings from the tray. Use Change or the + tile to add an MP4. Select it, stop it and play it again from the library. Use Remove to remove its library entry.
2. Drag another local MP4 from Explorer onto settings, then onto the visible Lumen tray icon. Verify that both imports appear in the library.
3. Tab through playback, Smart pause and Performance. Change a setting with the keyboard. Close and reopen settings to confirm it persisted.

Physical mixed-DPI and constrained-height displays, the three target Windows versions and 24-hour resource stability remain unverified. Phase 7 begins after `next` confirmation.

## Phase 7 — Monitor assignment, performance and x86

### Design and environment

- The host exposes one physical monitor. The multi-display fixtures will exercise routing and renderer behavior with recorded results. Real mixed-DPI monitors and alternative Windows builds require their own acceptance runs.
- Monitor assignments use the monitor interface identity when available. An unassigned screen follows the default wallpaper. Screens assigned the same path share a decoder. The primary video group can use the verified integrated decoder, while other groups use CPU playback so process-level GPU counters cannot confuse hardware verification across videos.
- The workspace initially contained x64 MSVC and SDK libraries only. Started acquiring the corresponding Microsoft x86 packages for a 32-bit build and a WOW64 runtime check.

### Implementation progress

- Added per-monitor settings, a display topology inventory, grouped playback routing and output-level visibility. Display connection notifications and Explorer's desktop events now refresh the topology and reattach the affected wallpaper surfaces. The System card shows assignment controls when multiple displays are available.
- The first x64 release with routing was **345,088 bytes** and passed the import gates. The next build was **345,600 bytes** after replacing Lite's intermediate DIB and GDI stretch with low-resolution row conversion and SSE2 expansion into the persistent presentation DIB.
- The native route fixture passed with three simulated display handles and two real H.264 videos. It verified a shared decoder and identical pixels for two equal-sized monitors, independent pixels on a third, individual group coverage, isolated file failure, topology replacement and deep-idle resume.
- Downloaded the Microsoft SDK x86 package. Visual Studio's catalog sizes differ from the delivered lengths, so retries use the server's range length and require the catalog SHA-256 to match.
- The verified x86 compiler built the complete source. The linker initially lacked `OLDNAMES.lib`. Adding the matching catalog-verified x86 CRT Store package resolved it.
- Added thumbnail reuse from a rendered CPU frame when available. The next x64 and x86 release builds passed both import gates at **347,136 bytes** and **297,984 bytes**, respectively. The earlier 345,600-byte x64 build passed CPU and Intel playback and measured 39,563,264 private bytes in the short 50%-output Lite sample, compared with 41,644,032 bytes in the Phase 6 sample.
- Verified Windows GUI PE headers for both targets. The first x86 runtime test identified the process as i386 under WOW64. An architecture-aware module enumerator subsequently verified the 32-bit Media Foundation modules and ran the complete CPU playback suite.
- The native System-card fixture verified assignment controls, per-display INI persistence, resetting to the default video, stable identity across a changed synthetic monitor handle and the single-display layout.
- Bounded the software decoder thread and output-pool hints using the Media Foundation transform attributes. Both targets rebuilt at the same file sizes. On the tunable build, the short x86 full-output sample measured 3.743% host CPU and 34,942,976 private working-set bytes. x86 Lite measured 3.304% and 38,952,960 bytes. A three-second x86 pause sampled 0.000% and 172,032 bytes.
- The final x64 run reported 3.125% host CPU and 34,930,688 private working-set bytes at 1080p30 and full output. Lite at 15 FPS and 50% output reported 3.092% and 39,727,104 bytes. The three-second pause sampled 0.000% and 106,496 bytes. Both CPU suites passed frame continuity, held-frame resume, Fit, Lite and static wallpaper recovery on exit or a file error.
- The Intel playback sample reported **0.667% host CPU** and **23,814,144 private working-set bytes**. Three active WDDM engine counters belonged to the approved Intel LUID. The separate CPU-only run reported zero active WDDM GPU engine counters and loaded no Direct3D, DXGI or DXCore modules.
- Added `README.md` with standard Visual Studio build instructions, usage and the final manual acceptance checklist. Sampled theme color pairs met the 4.5:1 contrast target, with 5.60:1 secondary text on cards, 4.85:1 secondary text on controls, and 5.32:1 dark text at the indigo end of the button gradient.
- The 90-second final x64 sample reopened settings twice and rebuilt its wallpaper surface after synthetic `WM_DISPLAYCHANGE` and `TaskbarCreated` messages. Across six 15-second samples, CPU playback used **3.151%–3.483% host CPU** and **39,378,944–39,489,536 bytes** private working set. GDI objects held at **28** and USER objects went from **26 to 25**.
- The same release entered deep idle **60.14 seconds** after the manual pause. The sampled frame stayed visible and new frames arrived after resume. The temporary playback process exited normally.
- The decode-only fixture used the same `CpuReader`, clip and 30 FPS pacing. It decoded 180 frames in 6.125 seconds, spent 2.219 seconds of process CPU time and measured **2.264% host CPU** before color conversion and presentation. Full CPU playback therefore exceeds the under-1% target on this host and clip. The longer CPU playback sample also exceeds the 35 MB private-working-set target.

### Final checkpoint — 2026-12-07

| Release | Size | Verification |
| --- | ---: | --- |
| `build/x64/lumen.exe` | 347,136 bytes | x64 Windows GUI, networking and GPU import gates, live CPU and Intel playback |
| `build/x86/lumen.exe` | 297,984 bytes | i386 Windows GUI, networking and GPU import gates, live CPU playback under WOW64 |

The source tree and build instructions are in the project root. The final acceptance checklist is in [README.md](README.md#acceptance-checklist).

Physical multi-monitor and mixed-DPI hot-plug, a real Explorer restart, the RTX 3050, Windows 11 22H2/23H2/24H2, a 2012-era dual-core PC, real battery/lid and Remote Desktop transitions, and a 24-hour endurance run remain unverified. The development machine has Intel UHD Graphics and an RTX 4050. All sampled GPU activity attributed to Lumen during verified integrated playback was on Intel.

## Motile branding — 2026-12-07

- Converted the supplied PNG to a nine-size Windows icon and embedded it in the executable for Explorer, the settings window and the notification area.
- Renamed the executable, Windows metadata and visible UI to Motile. The legacy instance channel prevents the two versions from running concurrently. The settings and a matching enabled startup entry can carry over to the new name.
- Built `motile.exe` at **531,456 bytes for x64** and **482,304 bytes for x86**. Both import checks passed. Windows extracted the supplied icon from both executables, and native checks verified the window title, settings icons, tray registration, portable preferences migration and startup entry migration on both builds.
- The renamed x64 release also passed the tray and settings regression suite, including the portable read-only configuration fallback and registry cleanup.
- Rechecked CPU playback, looping, pause and resume, Lite output, and wallpaper restoration on the renamed x64 release. The synthetic full-output sample measured 3.076% host CPU and 35,360,768 bytes of private working set. The three-second pause sample measured 0.065% host CPU and 208,896 bytes. The CPU targets remain open.

## Motile wordmark and transparent icon — 2026-12-07

- Replaced the embedded icon with the newly supplied transparent PNG. Cropped excess transparent space for small-size readability and retained nine Windows icon sizes.
- Added an antialiased GDI wordmark to the settings header with custom letterforms and a teal star over the i. Captured and inspected the rendered header at 125% DPI in `build/motile-header-preview.png`.
- Rebuilt both releases and passed the networking and GPU import checks. The x64 build is **553,984 bytes** and the x86 build is **505,344 bytes**. The release smoke tests passed Windows icon extraction, settings icons, tray registration and settings migration on both architectures.

## Motile regression verification — 2026-12-07

- Rechecked the PE machine type, GUI subsystem, and import gates on both current release files. Both architectures passed native icon extraction, settings icon, tray and legacy settings and startup migration checks.
- On the x64 release, the file picker, physical Explorer drops into settings, library paging, missing-file notices, keyboard removal, keyboard dropdown controls, and settings persistence passed. The live settings window rendered the wordmark at 125% DPI. Ten open-and-close cycles returned to 35 GDI and 28 USER objects.
- The command-line, single-instance, tray, registry cleanup and AppData fallback tests passed. Tiled-window coverage and foreground borderless fullscreen activated their respective pause rules and resumed when cleared.
- Live x64 and x86 CPU checks passed 1080p30 playback, loop continuity, Fit and Lite, retained pause frames, recovery from corrupt and missing media, and original wallpaper restoration. The short full-output CPU samples measured 2.750% host CPU and 34,963,456 bytes private working set on x64, and 3.662% and 34,914,304 bytes on x86. Short paused samples read 0.000% on both architectures, with 204,800 and 221,184 private bytes, respectively.
- Both releases passed Intel hardware playback, pause and resume, volume persistence and switching back to a fresh CPU-only process. All three active WDDM engine counters on each Intel run matched the approved adapter. The separate CPU-only run showed zero active WDDM GPU engine counters. The x64 Intel sample measured 0.667% CPU and 20,918,272 bytes private working set.
- Native fixtures compiled from the current source passed simulated battery, Saver, display, lid and session decisions, as well as simulated monitor routing, shared decoders, per-output file failure, topology replacement and monitor assignment persistence.
- Live CPU playback ignored synthetic session unlock while manually paused. It paused for an already-running executable on the list and resumed after the executable exited. Deep idle triggered at 60.10 seconds, retained the frame through a synthetic `TaskbarCreated` reattachment, and resumed with new frames.
- Right-clicking the actual Motile icon inside notification overflow opened the tray menu, and selecting Next wallpaper wrapped to the first library entry. An Explorer drop passed at the shell-reported position while overflow was closed. With overflow opened during that same drag, the shell reported the new icon rectangle, but the Motile drop target stayed at its old position. Dropping directly onto the overflow icon did not pass verification.
- CPU-only playback still missed the 1% host CPU target. The short 50%-output samples also exceeded the 35 MB private-working-set target. Hardware and compatibility checks still open include physical multi-monitor and mixed-DPI hot-plug, real battery and Remote Desktop transitions, RTX 3050, the other target Windows builds, and a 24-hour endurance run.

## Energy Saver pause fix — 2026-12-07

- Reproduced the failure on Windows 11 26H2 with the saved saver action set to Pause. Windows sent legacy Battery Saver state 0 and Energy Saver state 1. The original release continued playing.
- Registered the Windows 11 Energy Saver notification alongside the legacy notification. Standard and High Savings apply the saved saver action. After a valid Energy Saver notification, its state takes precedence over the legacy flag.
- Rebuilt x64 and x86. Both passed the import checks. With the host’s actual Energy Saver state still active, both builds displayed `Paused: Battery Saver` with the saver action set to Pause. The x64 build also paused with Integrated GPU selected and continued playing when the temporary profile chose Do nothing.
- The native rules fixture passed legacy fallback, Standard and High Savings, invalid notifications, precedence over a conflicting legacy event, the 15 FPS limit and returning to Off. The verification did not toggle the host power setting.

## Multi-worker pause working-set trim — 2027-01-01

- Updated `WaitUntil` in `player.cpp` so immediate pause working-set trimming (`SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1)`) checks `worker.paused` instead of `worker.paused && worker.allowGpu`. Every paused video group now triggers the transition trim rather than only the first group, while per-monitor desktop-covered pauses (`worker.covered`) continue to avoid trimming active groups.
- Checked multi-worker safety: `SetProcessWorkingSetSize(-1, -1)` is serialized by the Windows kernel process working-set lock, only moves cold pages out of the working set without freeing decoder or frame allocations, and runs once per pause transition per started worker (subsequent wakeups inside the pause loop remain guarded until resume).
- Rebuilt `build/x64/motile.exe` (**553,984 bytes**) and `build/x86/motile.exe` (**505,344 bytes**) with `build.bat`; both passed the size and import checks.
- Verified with `.lumen-phase7-route-test.cpp` (two video groups across three simulated displays) and a multi-worker pause-trim fixture: private working set dropped from **40,239,104 bytes** to **163,840 bytes** with two active groups, and from **11,534,336 bytes** to **86,016 bytes** when only a secondary (`allowGpu = false`) group was playing and paused, followed by repeated pause/resume cycles and clean shutdown.

## Lite DIB sizing and scaled SSE2 path — 2027-01-01

- Updated `CpuFrames::Target` in `render_cpu.cpp` to allocate `output` at `liteWidth × liteHeight` instead of full monitor `width × height`, removing the intermediate `row` and `expandX` buffers and per-scanline expansion in `Render`.
- Updated `CpuFrames::Paint` to keep 1:1 `BitBlt` at 100% and scale Lite targets once at presentation via `StretchBlt(..., COLORONCOLOR)` inside a `SaveDC`/`IntersectClipRect`/`RestoreDC` scope so partial paint regions and `Fill`/`Fit`/`Stretch`/`Center` letterboxing remain aligned. Updated `CpuFrames::CapturePreview` to read from `liteWidth × liteHeight`.
- Added pure-SSE2 conversion helpers `ConvertEightHalf` (2:1 aligned downscale) and `ConvertEightScaled` (arbitrary `xMap` scaled/unaligned widths) in `render_cpu.cpp` using `ConvertEight` and `<emmintrin.h>` intrinsics only, keeping the x86 SSE2 build intact.
- Rebuilt `build/x64/motile.exe` (**553,984 bytes**) and `build/x86/motile.exe` (**505,856 bytes**) with `build.bat`; both passed the size and import checks.
- Verified with `.lumen-phase3-render-test.cpp` (x64), `.lumen-phase7-route-test.cpp` (x64), and a Lite renderer fixture on both x64 and x86 covering `ConvertEightHalf`, `ConvertEightScaled`, 50%/75%/100% rendering, all four fit modes, partial-clip `Paint`, and `CapturePreview`. In a single-process `Render`+`Paint` benchmark on `build/phase3-1080p-smooth.mp4` (1920×1080), private working set measured **34,525,184 bytes** (100%), **30,900,224 bytes** (75% Lite), and **28,307,456 bytes** (50% Lite). Live `motile.exe` host runs in the sandbox were blocked by `UserGpuPreferences` HKCU registry permissions.

## Library removal, monitor cleanup and profile preservation — 2027-01-01

- Updated `ui.cpp` to track `selectedSlot` and `selectedPath` separately from the playing `activeSlot` (via keyboard focus, `VK_LEFT`/`VK_RIGHT`, `Ctrl`+click, or right-click), render an indigo border on a non-playing selected tile, enable `Remove` whenever the selected tile is on the visible page (even while stopped or on later pages), and send `selectedSlot` on `IDC_LIBRARY_REMOVE`.
- Updated `settings.cpp` and `main.cpp` so `RemoveLibraryVideo` deletes matching `Monitor.*` `Video` assignments (including disconnected displays, removing empty `Monitor.*` sections) and compacts remaining library entries in place (`CompactLibrary` / `SyncLibrarySlots`) while preserving volatile entries and existing sparse `motile.ini` loading. Updated `AddLibraryVideo` to append after the last occupied slot so new additions do not fill earlier holes out of order. Updated `ExecuteUiCommand` (`UiCommand::RemoveLibraryVideo`) to remove the entry cleanly before clearing `Playback.Video` when the default video was deleted.
- Updated `SaveProfile` in `settings.cpp` so switching between `Eco`, `Balanced`, and `Quality` updates only `Profile`, `FPS`, and `Resolution`, leaving `OnBattery` and `OnSaver` intact.
- Rebuilt `build/x64/motile.exe` (**556,032 bytes**) and `build/x86/motile.exe` (**507,392 bytes**) with `build.bat`; both passed the size and import checks.
- Verified with `.lumen-phase7-settings-test.cpp` (x64) and an end-to-end `ControllerProc` + `SettingsProc` fixture on both x64 and x86 covering legacy sparse `motile.ini` loading, preserving `OnBattery=2` and `OnSaver=1` across `Eco`/`Quality`/`Balanced` switches, removing non-playing/stopped/page-2 library tiles via `Remove`, compacting library order across reload, appending new videos at the end, and deleting both connected and disconnected `Monitor.*` INI entries.

## Per-group iGPU routing and topology reset handling — 2027-01-01

- Updated `IsIntegratedOutput` and `IntegratedAdapter::Find` in `gpu_select.cpp` so an approved integrated adapter is accepted when it drives at least one active monitor rather than requiring every connected monitor on the host, while preserving all DXGI, DXCore, vendor, and VRAM safety checks. Added `MonitorLooksIntegrated` (`user32.dll` only) so `Auto` group selection does not load GPU DLLs.
- Updated `render_igpu.h` and `render_igpu.cpp` to track `topologyReset` (`TopologyReset()`) on `DXGI_ERROR_DEVICE_RESET` returned by `Frame` (`!IsCurrent()`, `MonitorFromWindow` mismatch) and `Rebind` (display count, size, or driver mismatch), while `Bind` continues to require every monitor in the bound group to be driven by the approved integrated adapter.
- Updated `ConfigurePlayers`, `PlayIntegrated`, `PlaySelection`, and `ReadPlayerView` in `player.h` and `player.cpp`:
  - `ConfigurePlayers` picks at most one iGPU-eligible group before launching workers (primary display's group if all its monitors are iGPU-eligible, else the first eligible group; `allowGpu` stays `false` for all groups in `Cpu` mode with zero GPU DLLs loaded).
  - If a group has any monitor on a discrete GPU (e.g., a shared video across iGPU + dGPU monitors), the whole group remains on one CPU decoder without spawning a second decoder.
  - Kept atomic `integratedActive` claim/release around `PlayIntegrated` with no fallback to other groups until the next restart.
  - Topology-triggered `DXGI_ERROR_DEVICE_RESET` does not trigger the 60-second GPU failure cooldown or overwrite per-video tuning with CPU, and `RestartPlayback` clears stale GPU cooldowns on monitor hot-plug or per-monitor assignment changes.
- Updated `main.cpp` and `ui.cpp`: `kDesktopRefreshMessage` restarts playback on topology changes so group engines re-evaluate, updated `NoAdapter` / tooltip text for group-based iGPU routing, and `UpdateSettingsVideoDetails` displays `<Adapter> + CPU` only when both an iGPU group and a CPU group are actively playing with frames (keeping audio enabled only when the primary display's group is on iGPU).
- Rebuilt `build/x64/motile.exe` (**558,592 bytes**) and `build/x86/motile.exe` (**509,440 bytes**) with `build.bat`; both passed the size and import checks.
- Verified with `.lumen-phase4-policy-test.cpp` (x64), `.lumen-phase7-route-test.cpp` (x64), `.lumen-phase7-settings-test.cpp` (x64), and a mixed-GPU routing fixture on both x64 and x86 covering adapter whitelist checks, zero-DLL `Cpu`/`Auto` startup, whole-group CPU fallback for mixed shared video, secondary-group iGPU selection when primary is off-adapter, `<Adapter> + CPU` / audio reporting, and cooldown clearing on topology changes. Physical mixed-adapter multi-monitor hardware (e.g., live RTX 3050 external monitor + Intel panel) remains to be tested on real hardware.

## Low-frequency pause-list check and Mica removal — 2027-01-01

- Replaced the WMI `Win32_ProcessStartTrace`/`Win32_ProcessStopTrace` watcher thread in `rules.cpp` (which failed with `Access denied` for non-admin accounts and pulled in `<wbemidl.h>`/`render_cpu.h`) with a 3-second Win32 timer (`kProcessTimer = 3`, `kProcessCheckMs = 3000`, `ProcessTimer`).
- `UpdateProcessWatch` starts the timer only when monitoring is active, `PauseListed` is enabled, `HasListedApps(rules.options.apps)` finds a non-empty entry, no listed process handle is already being waited on via `RegisterWaitForSingleObject`, and the system is not paused by lock, display-off/lid/suspend, or remote session.
- Removed the unused `DWMWA_SYSTEMBACKDROP_TYPE` (`DWMSBT_MAINWINDOW` Mica) request from `ApplyBackdrop` in `ui.cpp`, keeping dark title bar and rounded window corners.
- Rebuilt `build/x64/motile.exe` (**556,032 bytes**) and `build/x86/motile.exe` (**507,904 bytes**) with `build.bat`; both passed the size and import checks.
- Verified with `.lumen-phase5-rules-test.cpp` (x64), `.lumen-phase7-settings-test.cpp` (x64), and a `process_timer_test` fixture on both x64 and x86 confirming the timer stays off when the pause list is empty, separator-only, disabled, or inactive, detects a newly launched windowless listed executable within ~3 s, stops the timer while tracking its handle, and resumes playback when the process exits.

## Tray overflow mid-drag drop target tracking — 2027-01-01

- Diagnosed why dropping onto the tray icon failed when notification overflow opened mid-drag on Windows 11: `TopLevelWindowForOverflowXamlIsland` emits `EVENT_OBJECT_SHOW` / `EVENT_OBJECT_LOCATIONCHANGE` once at popup creation while `Shell_NotifyIconGetRect` is at its starting animation rectangle (`y = 1027..1077`), and its internal XAML grid then animates upward over ~250 ms (`y -> 948..998`) via Composition without firing further Win32 `EVENT_OBJECT_*` WinEvents. `RefreshTrayDrop` was never notified again after the animation settled.
- Updated `tray_drop.cpp` (`StartSettleTimer`, `SettleTimer`, `StopSettleTimer`, `ShellEvent`, `RefreshTrayDrop`) to run a short 50 ms settling timer only while a drag is active and a shell tray/overflow WinEvent just occurred (600 ms initial window, extended up to 1.5 s while `Shell_NotifyIconGetRect` changes, stopped immediately on drag end or teardown).
- Rebuilt `build/x64/motile.exe` (**556,544 bytes**) and `build/x86/motile.exe` (**508,416 bytes**) with `build.bat`; both passed the size and import checks.
- Verified with `.lumen-phase6-drop.py` (`MOTILE_DROP_IN_OVERFLOW=1` on both x64 and x86, plus standard taskbar drop on x64): after overflow opened mid-drag, `Motile.TrayDrop` tracked `Shell_NotifyIconGetRect` to `(1147, 948, 1197, 998)` and physical Explorer OLE drops onto both the settings window and the overflow icon imported and selected the MP4s.

## Windows 11 Slideshow Z-order recovery — 2027-01-02

- **Root cause**: On Windows 11 raised `Progman` desktops, each Slideshow wallpaper change caused Explorer to create, reorder, and show a new child `WorkerW` inside `Progman` directly behind `SHELLDLL_DefView` (`EVENT_OBJECT_CREATE`, `EVENT_OBJECT_REORDER`, `EVENT_OBJECT_SHOW`, `EVENT_OBJECT_LOCATIONCHANGE`), burying Motile's `Lumen.Wallpaper.Surface` windows while Motile stayed `Playing` (`PauseReason::None`). `rules.cpp` ignores `Progman`/child `WorkerW` windows, and `desktop.cpp`/`main.cpp` did not watch shell desktop `WorkerW` creation/reorder events or `SPI_SETDESKWALLPAPER` (`RevealDesktop` also used `SWP_NOZORDER`).
- Updated [desktop.h](file:///d:/Live Wallpaper/desktop.h), [desktop.cpp](file:///d:/Live Wallpaper/desktop.cpp), and [main.cpp](file:///d:/Live Wallpaper/main.cpp):
  - Added an Explorer-scoped WinEvent hook (`EVENT_OBJECT_CREATE`..`EVENT_OBJECT_REORDER`, filtered to `WorkerW`, `Progman`, and `SHELLDLL_DefView`) registered in `AttachDesktop` and unhooked in `DetachDesktop`, posting a coalesced `kDesktopOrderMessage` (`WM_APP + 7`) to the controller window (alongside handling `WM_SETTINGCHANGE` for `SPI_SETDESKWALLPAPER`). No polling timers were added.
  - Added `RestackDesktop` in `desktop.cpp` (and called it from `RevealDesktop` after showing surfaces) to verify surface parent/geometry and, when a visible `WorkerW` appears ahead of a surface under `Progman`, move surfaces in place immediately behind `SHELLDLL_DefView` via `SetWindowPos` without tearing down surfaces, CPU bitmaps, or iGPU DirectComposition targets (while guarding against transient mid-transition `WorkerW` replacement so surfaces stay parented to `Progman`, falling back to `QueueDesktopRefresh` only on genuine layout/parent mismatch).
- Rebuilt `build/x64/motile.exe` (**558,080 bytes**) and `build/x86/motile.exe` (**509,440 bytes**) with `build.bat`; both passed the size and import checks.
- Verified across **both `x64` and `x86`** in **CPU mode** (`CPU only`) and **iGPU mixed mode** (`Intel(R) UHD Graphics + CPU`, per-monitor) against 5 consecutive `IDesktopWallpaper::AdvanceSlideshow` transitions while `Playing` plus 2 transitions while `Paused: Manual` and resume: surfaces kept identical HWNDs in place (`child[1..2]` above `WorkerW`), status/engine remained intact without restarting, GPU DLLs stayed unloaded in CPU mode, discrete NVIDIA DLLs never loaded, and paused CPU idle usage measured **0.000%** over 3 seconds. Also verified `.lumen-phase2-layout-test.cpp`, `.lumen-phase4-policy-test.cpp`, `.lumen-phase5-rules-test.cpp`, and `.lumen-phase7-route-test.cpp`.
