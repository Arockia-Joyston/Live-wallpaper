ROLE
You are a senior Windows systems engineer who writes tiny, fast, robust native C++ (Win32, COM, Direct3D 11, Media Foundation). You write complete, compiling code with no placeholders, no "TODO", and no pseudo-code.

PROJECT
Build "Lumen", a professional, ultra-lightweight live wallpaper app for Windows 11 (22H2, 23H2 and 24H2) that also runs well on old, low-end PCs (dual-core CPU, 4 GB RAM, hard disk, no AVX). It plays the user's own MP4 videos behind the desktop icons. The user's machine has an Intel/AMD integrated GPU plus an NVIDIA RTX 3050. Lumen must NEVER wake or use the RTX 3050. It renders on the CPU by default and uses the integrated GPU only when necessary.

HARD CONSTRAINTS (non-negotiable)
1. The final lumen.exe must be under 1 MB (target 300-600 KB). Report the exact size after each build.
2. Language: C++17, pure Win32 API. No Qt, no Electron, no .NET, no WebView, no Boost, no FFmpeg, no libVLC, no third-party libraries at all. Use only DLLs that ship with Windows (Windows 10 1809+ and Windows 11).
3. Avoid iostream and heavy STL. Prefer Win32 APIs, fixed buffers and small custom helpers. Static CRT (/MT).
4. Portable: single exe, no installer, no admin rights, no files written outside its own folder, except the fallback config in %APPDATA%\Lumen if the exe folder is read-only, and the optional HKCU Run key.
5. Privacy: no networking code, no Winsock/WinHTTP/WinINet imports, no telemetry, no update checks, no ads. I will verify with dumpbin /imports.
6. Videos are never bundled. The user adds their own. Store only file paths.
7. Performance budgets, 1080p 30fps H.264 on a typical laptop:
   - Private working set while playing: under 35 MB
   - While paused: under 10 MB
   - CPU: under 1% while playing
   - Zero activity on the RTX 3050 (verify in Task Manager GPU column)
   - 0% CPU and no timers firing while paused (event-driven, no polling loops)
8. GPU SAFETY: Lumen must never use or wake the NVIDIA RTX 3050 or any NVIDIA/discrete GPU, in any mode. Default rendering is CPU-only. The integrated GPU is used only when necessary (see Auto engine). If no integrated GPU exists, Lumen stays CPU-only. Never call D3D11CreateDevice or D3D12CreateDevice with a null or default adapter. Never create any device on an adapter before it has been classified as integrated, using only IDXGIAdapter1::GetDesc1 and, when available, DXCore properties. The settings UI must be drawn with GDI/GDI+ only (CPU). No Direct2D, DirectWrite, WPF or XAML.
9. d3d11.dll, dxgi.dll and dxcore.dll must be delay-loaded or loaded with LoadLibrary, so CPU-only mode never loads any GPU library. Newer Windows APIs (DwmSetWindowAttribute attributes, GetDpiForWindow, SetProcessInformation, high-resolution timers, IDXGIFactory6) are resolved dynamically with fallbacks, so the exe starts on older Windows 10 builds.
10. OLD PC SUPPORT: ship x64 and x86 builds. Baseline CPU is SSE2, with no AVX/AVX2 assumptions. In CPU mode with 720p-class output at 30 fps on a dual-core CPU from about 2012: CPU under 20%, working set under 45 MB, no dropped frames after auto-tuning. The rest of the system must stay responsive: decode thread at below-normal priority, EcoQoS (process power throttling) where available, low I/O priority.

CORE TECHNIQUES
- Desktop attach: send message 0x052C to the Progman window (wParam 0xD, lParam 1), then locate the WorkerW window. On Windows 11 24H2 the layout changed, so search both as a sibling of SHELLDLL_DefView and as a child of Progman, and handle both. Create one borderless child window per monitor and SetParent it to the correct desktop window so it sits behind the icons. Do not inject into explorer.exe or any other process.
- Software backend (DEFAULT, no GPU at all): IMFSourceReader with hardware transforms and DXVA disabled (MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS = FALSE, MF_SOURCE_READER_DISABLE_DXVA = TRUE, no DXGI device manager), so Windows' built-in H.264 decoder runs on the CPU. Decode on a worker thread. Convert and scale only the frames that will actually be shown (drop frames before colour conversion when the FPS cap is below the source rate). Scale to the monitor's target size once per distinct monitor resolution, using the chosen fit mode, into a persistent DIB section per monitor, then present with BitBlt (1:1, no stretching at paint time). Use a waitable timer for frame pacing, high-resolution where available, and never leave timeBeginPeriod active. Loop seamlessly: on end of stream, seek to 0 and keep the last frame on screen until the first frame after the seek is ready, with a continuous timeline offset so there is no drift or visible gap.
- Playback (integrated-GPU backend only): IMFMediaEngine in frame-server mode (no playback window). SetLoop(TRUE) for seamless looping, muted by default. A custom timer drives TransferVideoFrame to a D3D11 texture, then presents through a DXGI swap chain per monitor. One shared decoder feeds all monitors.
- FPS cap: user-selectable 15, 24, 30, 60. This caps the present/transfer rate. Note in the UI that a 30 fps source file works best for Eco mode.
- GPU choice: the integrated GPU is selected only through an explicit whitelist. Enumerate adapters with GetDesc1 only (no device creation). Accept an adapter as integrated if DXCore reports IsIntegrated, or else by heuristic: Intel (vendor 0x8086) that is not an Arc card, or AMD (0x1002) with under 1 GB dedicated VRAM. Always reject NVIDIA (0x10DE), any adapter with 1 GB or more of dedicated VRAM, and the Microsoft Basic Render Driver. Create the D3D11 device on the chosen adapter explicitly (D3D_DRIVER_TYPE_UNKNOWN with that adapter) and give it to Media Foundation via IMFDXGIDeviceManager. Also write the "GpuPreference=1;" string value (power saving) under HKCU\Software\Microsoft\DirectX\UserGpuPreferences, with the exe's full path as the value name, so Windows keeps the process off the discrete GPU. If no adapter passes the whitelist, or the iGPU fails to decode the file, stay on the software backend and show a small notice in the UI.
- Auto engine (default): start on the software backend. Measure decode+convert time per frame and dropped frames. If frame time exceeds 80% of the frame interval for 3 seconds: step 1, reduce output resolution one level (100% to 75% to 50%). Step 2, if still struggling after 5 more seconds and a whitelisted integrated GPU exists, switch to the integrated-GPU backend. Step 3, otherwise reduce FPS (60 to 30 to 24 to 15). Remember the final result per video in lumen.ini so it does not flap, and never switch engines more than once per minute.
- Decode check: in the integrated-GPU backend, detect when the file cannot be hardware decoded and warn the user once instead of silently burning CPU. In the software backend, warn if the file is too heavy for this CPU even at the lowest settings.
- Event-driven rules, no polling: SetWinEventHook (EVENT_SYSTEM_FOREGROUND, EVENT_OBJECT_LOCATIONCHANGE, EVENT_SYSTEM_MINIMIZESTART/END, EVENT_OBJECT_SHOW/HIDE), RegisterPowerSettingNotification, WTSRegisterSessionNotification, WM_DISPLAYCHANGE, WM_DPICHANGED, and the TaskbarCreated message.

FEATURES
A. Wallpaper
  1. MP4 (H.264) video wallpaper with seamless looping. Add by file picker or drag and drop onto the settings window or tray icon.
  2. Library of added videos, shown as 16:9 thumbnails generated with IShellItemImageFactory (no image libraries). Supports remove and re-select. Missing files show a "file not found" state, never a crash.
  3. Fit modes: Fill (default), Fit, Stretch, Center.
  4. Volume slider and Mute, muted by default.
  5. Multi-monitor: one window per monitor, hot-plug aware. Choose "same video on all monitors" or a different video per monitor.
  6. Restore the user's original static wallpaper on exit. Never leave a black desktop. Handle explorer.exe restarts by re-attaching on TaskbarCreated.

B. Smart power saving (each rule can be toggled, all on by default)
  7. Pause when the desktop is completely covered. Per monitor, event-driven. Collect visible top-level windows, skipping minimized, cloaked (DWMWA_CLOAKED), tool windows, our own windows and the shell windows. Union their rectangles with CombineRgn and pause that monitor if the union covers the whole monitor, so snapped and tiled windows count.
  8. Pause while gaming. Use SHQueryUserNotificationState (D3D fullscreen, presentation mode, busy) plus the covered-desktop check for borderless-windowed games. Include a user-editable "always pause when these apps run" list of exe names.
  9. Battery saver mode with two separate dropdowns: when "on battery" and when "Battery Saver is on". Options for each: Do nothing / Limit to 15 fps / Pause. Defaults: on battery = Do nothing, battery saver = Pause.
  10. Pause on session lock, screen off, and remote desktop sessions.
  11. Deep idle: after the wallpaper has been paused for 60 seconds, release the media engine and decoder buffers (keep the last frame visible) and trim the working set with EmptyWorkingSet. Resume instantly when the rule clears.
  12. Performance profiles: Eco (15 fps, reduced resolution, pauses aggressively), Balanced (30 fps, default), Quality (60 fps). Picking a profile sets the individual options, which the user can still fine-tune.

C. App behavior
  13. Tray-only background process with a tray icon whose tooltip shows the state (Playing / Paused: reason).
  14. Tray menu: Pause or Resume, Mute or Unmute, Next wallpaper, Open Lumen, Performance profile submenu, Start with Windows (checkbox), Exit. Left-click toggles pause. Double-click opens settings.
  15. Optional Start with Windows via HKCU\Software\Microsoft\Windows\CurrentVersion\Run. Off by default and removed cleanly when unchecked.
  16. Single instance via a named mutex. A second launch just opens the first instance's settings window.
  17. Per-monitor DPI v2 awareness via the manifest.
  18. Settings saved to lumen.ini beside the exe via Get/WritePrivateProfile. Writes happen only when a setting changes.
  19. Graceful failure for corrupt files, missing codecs, unplugged monitors, GPU device lost (recreate the device) and a closed lid. Never crash and never leave the desktop blank.
  20. Command line: --settings, --pause, --resume, --exit.

D. Compatibility and GPU safety
  21. Render engine setting: Auto (default) / CPU only / Integrated GPU. NVIDIA and other discrete GPUs are never offered or used. If no integrated GPU exists, the Integrated GPU option is disabled with a tooltip.
  22. Auto engine with the escalation and auto-degrade steps described in CORE TECHNIQUES.
  23. Lite rendering: output resolution Auto / 100% / 75% / 50% of the monitor resolution, scaled up to fill the screen, for weak CPUs.
  24. Video advice: if the file is above 1080p, above 30 fps, or too heavy for this CPU, show a friendly one-line tip recommending 720p or 1080p, 30 fps, H.264, no audio, 6 Mbps or less.
  25. First-run check: detect CPU core count, installed RAM and adapter descriptions (descriptions only, no device creation). With 2 cores or fewer, or 4 GB RAM or less, start in the Eco profile with Lite resolution on Auto.
  26. Footer action in settings: "Remove Lumen's registry entries", which deletes the Run key and the GpuPreference value.

SETTINGS UI (minimal, native, created on demand)
Create the window only when opened and fully destroy it when closed so it costs no RAM when hidden. Fixed size about 520x680 at 100% DPI, scaled per DPI. Single page, no tabs, scrollable only if DPI scaling requires it. Owner-drawn with GDI so it matches the theme (GDI+ is allowed since it ships with Windows). Sections as rounded cards, top to bottom:
  1. Header: "Lumen" wordmark with a small status chip (green dot = Playing, amber = Paused plus reason, grey = Idle).
  2. Now Playing card: 16:9 preview thumbnail, file name, resolution and fps, Change button.
  3. Library: horizontal grid of thumbnails with a "+" add tile. Active item gets a 2px accent-gradient border.
  4. Playback: Fit mode dropdown, Volume slider, FPS segmented control [15 | 24 | 30 | 60].
  5. Smart Pause: toggle switches for Desktop covered, Gaming, Session locked, plus the Battery dropdowns and the "always pause for" app list.
  6. Performance: Profile segmented control [Eco | Balanced | Quality], Render engine segmented control [Auto | CPU only | Integrated GPU], Resolution dropdown [Auto | 100% | 75% | 50%], and a read-only line showing the active engine (for example "CPU only" or "Intel UHD 620"). Never display or list a discrete GPU as selectable.
  7. System: toggle "Start with Windows", and per-monitor video assignment when more than one monitor is connected.
  8. Footer: version, "No internet. No telemetry. No ads." in muted text, and the "Remove Lumen's registry entries" link.
Use DwmSetWindowAttribute for DWMWA_USE_IMMERSIVE_DARK_MODE, DWMWA_WINDOW_CORNER_PREFERENCE (round) and DWMWA_SYSTEMBACKDROP_TYPE (Mica, if available, else solid fallback). Use the Segoe UI Variable font (fall back to Segoe UI), with 12 pt body, 20 pt wordmark and 11 pt secondary text.

THEME: "MIDNIGHT GRAPHITE" (dark Fluent look)
  Background       #0F1115
  Card surface     #181B22
  Border / hover   #232733
  Primary text     #E8EAF0
  Secondary text   #8B93A7
  Accent (indigo)  #6C7BFF
  Accent 2 (teal)  #3DD6C6   (used for the "playing" state)
  Danger           #FF5C6C
  Warning          #FFB84D
Accent gradient #6C7BFF to #3DD6C6 is used only on: the active thumbnail border, the primary button, switches that are ON, and the slider fill. Elsewhere stay flat and quiet. Use 8px corner radius, 16px outer padding, 12px gaps, a 4/8 px spacing grid, smooth 120 ms hover transitions (timer-driven only while animating), a visible focus ring, full keyboard navigation, and a minimum text contrast of 4.5:1. Tray icon: a simple soft-gradient circle or play-triangle glyph, provided at 16, 32 and 48 px, generated in code or as a tiny .ico.

BUILD SETUP
  - Provide build.bat that builds with cl.exe and rc.exe from a VS 2022 developer prompt (no IDE project required). It takes one argument, x64 (default) or x86. x86 builds add /arch:SSE2.
  - Release flags: /O1 /Os /GL /Gy /GS- /MT /DNDEBUG /DUNICODE /D_UNICODE /EHsc-, linker /LTCG /OPT:REF /OPT:ICF /MERGE:.rdata=.text /SUBSYSTEM:WINDOWS, no default libs that are not needed. Do not use UPX or any packer.
  - Delay-load d3d11.dll, dxgi.dll and dxcore.dll (/DELAYLOAD with delayimp.lib) or use LoadLibrary, so CPU-only mode never loads them.
  - Embed the manifest (per-monitor DPI v2, comctl32 v6, asInvoker, supportedOS for Win10/11, longPathAware) plus the icon and version info via a .rc file.
  - Print the final exe size and run dumpbin /imports to confirm that there are no networking DLLs.

PROJECT LAYOUT
  main.cpp (entry, mutex, message loop, tray)
  desktop.cpp/.h (Progman/WorkerW attach, per-monitor windows, hot-plug)
  player.cpp/.h (playback controller, frame clock, loop, Auto engine tuning)
  render_cpu.cpp/.h (Source Reader software decode, scaling, DIB present)
  render_igpu.cpp/.h (D3D11 on the integrated GPU, Media Engine frame-server, swap chains)
  gpu_select.cpp/.h (adapter whitelist, DXCore, registry GpuPreference)
  rules.cpp/.h (cover, game, battery, session, deep-idle state machine)
  settings.cpp/.h (ini load/save, library, Run key, first-run defaults)
  ui.cpp/.h (theme, owner-drawn controls, settings window)
  theme.h (colors, sizes, fonts), resource.h, lumen.rc, lumen.manifest, build.bat

HOW YOU MUST WORK
  1. Before coding, list in 10 lines or fewer any assumptions you made. Make sensible decisions yourself and do not ask me questions.
  2. Build in phases and stop after each one, giving me complete files that compile and a short test checklist:
     Phase 1: project skeleton, manifest, single instance, tray, ini settings.
     Phase 2: desktop attach (including the 24H2 layout), solid-color test window on every monitor.
     Phase 3: software backend (Source Reader, CPU-only decode, frame pacing, seamless loop, Lite resolution, FPS cap, one decode shared across monitors). No GPU library may be loaded in this phase.
     Phase 4: integrated-GPU backend (adapter whitelist, D3D11 plus Media Engine frame-server, swap chains), Auto engine escalation and auto-degrade, fallbacks.
     Phase 5: pause rules (covered, gaming, battery, session lock), deep idle, explorer-restart recovery.
     Phase 6: settings UI with the Midnight Graphite theme, library thumbnails, drag and drop.
     Phase 7: multi-monitor hot-plug, per-monitor video assignment, size and RAM tuning, x86 build.
  3. Each phase must build on the previous one without breaking it. Show only the files that changed, in full.
  4. Check every HRESULT and handle errors. Release every COM object. No leaks, so 24 hours of uptime must leave memory flat.
  5. After Phase 7, give a final acceptance checklist, including exe size for x64 and x86, RAM numbers, how to prove the RTX 3050 is untouched (Task Manager GPU engine columns stay at 0 for lumen.exe), how to prove d3d11.dll and dxgi.dll are not loaded in CPU-only mode (tasklist /m lumen.exe), and how to test each pause rule.
  6. Final deliverable: the complete source tree of the finished, working app with build instructions, so I can build lumen.exe and run it.


  COMPILATION & EXECUTION SAFEGUARDS
- Output ONE phase per turn and wait for my "next" confirmation before proceeding. Never abbreviate code with "// ..." or omit functions.
- Generate the app/tray HICON procedurally in C++ via GDI/GDI+ (CreateIconIndirect) so rc.exe requires no external .ico binary file.
- In the CPU (IMFSourceReader) backend, deselect the audio stream (video-only) to keep CPU usage minimal and avoid WASAPI boilerplate; support audio/volume only in the IMFMediaEngine (iGPU) backend (disable or note this in UI when on CPU mode).
- Use standard /MT CRT startup without /NODEFAULTLIB so MSVC links cleanly without custom CRT shims.
- Write the UserGpuPreferences registry key at startup before loading any GPU DLLs (protecting future runs via Windows policy and the current run via the explicit adapter whitelist).