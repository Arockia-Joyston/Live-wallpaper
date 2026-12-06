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
