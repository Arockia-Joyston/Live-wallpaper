# Motile

Motile is a portable Win32 live-wallpaper player for local H.264 MP4s. It runs in the notification area and loads its settings window on demand.

## Build

Install Visual Studio 2022 Build Tools with **Desktop development with C++**, MSVC v143 x64/x86 tools, and a Windows SDK. Open the developer prompt for the intended target, change to the source folder, and run the matching command.

| Developer prompt | Command | Executable |
| --- | --- | --- |
| x64 Native Tools | `build.bat x64` | `build\x64\motile.exe` |
| x86 Native Tools or x64-to-x86 Cross Tools | `build.bat x86` | `build\x86\motile.exe` |

The build prints the exact file size and writes a `dumpbin /imports` report beside the executable. It rejects a build of 1,000,000 bytes or larger and checks for networking and statically linked GPU DLLs. The x86 build uses SSE2. No installer or administrator permissions are required to run Motile.

## Use

- Run `motile.exe --settings`, or double-click its tray icon. Add an MP4 with **Change**, the library **+** tile, or a drop onto the settings window or the visible tray icon. Videos stay in their existing locations.
- Open **System** while two or more displays are connected. Choose **Different video per monitor**, select a display, and pick a library video. **Use the default video** follows the video selected from the main library. Reconnecting a known display restores its saved assignment.
- **CPU only** uses software decoding with video only. **Auto** starts on CPU. **Integrated GPU** requires an approved adapter driving the active displays. Identical paths share playback. At most one video group uses the integrated decoder, and audio belongs to the primary display’s group.
- `motile.exe --pause` and `motile.exe --resume` control manual pause. Smart pause rules apply independently. `motile.exe --exit` closes the process and exposes the existing Windows wallpaper.

Settings live in `motile.ini` beside the executable. A read-only folder uses `%APPDATA%\Motile\motile.ini`. Start with Windows is optional. The footer can remove the startup and GPU preference entries.

When upgrading from Lumen, put `motile.exe` in the same folder. Motile copies the legacy INI on first run and carries over an enabled Windows startup entry for the executable in that folder.

## Acceptance checklist

1. Build both targets. Confirm both files are below 1 MB, check their PE machine types, and read each imports report. Compare the latest sizes and resource samples in [works_done.md](works_done.md).
2. Play a 1080p30 H.264 file with settings closed. In Task Manager, record CPU and private working set during sustained playback and again while paused. Check the targets of under 1% CPU and 35 MB during playback, with 0% CPU and under 10 MB while paused. Monitor the same process across a 24-hour run and record its working set and handle counts.
3. Identify the RTX 3050 by name and GPU number on Task Manager’s **Performance** tab. Enable **GPU** and **GPU engine** on **Details**, then watch the Motile row in Auto, CPU only, and Integrated GPU modes. The RTX 3050 should show no activity attributable to Motile. The integrated mode should report only the approved integrated adapter for Motile. In a fresh CPU-only process, run the following command and check that `d3d11.dll`, `dxgi.dll`, and `dxcore.dll` are absent.

   ```bat
   tasklist /fi "IMAGENAME eq motile.exe" /m
   ```

4. Tile windows to cover one display completely, then uncover part of it. Only the covered display should pause. Try borderless fullscreen and presentation mode. Add a locally running executable to the **Pause for these apps** list, then close it and check that playback resumes. Where Windows denies the process-start subscription, visible window events still drive reevaluation and a newly launched windowless process can be picked up on a later reevaluation.
5. Test **On battery** and **Battery Saver** separately with **Do nothing**, **Limit to 15 fps**, and **Pause**. Verify event-driven pause on session lock, screen off, lid close, and Remote Desktop. Change manual pause while an automatic rule is active and check that it remains independent.
6. Pause for 60 seconds and verify that the last frame stays visible and playback resumes after decoder release. Restart Explorer, disconnect and reconnect a monitor, and repeat with different DPI settings. Compare a shared video with different videos, and confirm that a missing or corrupt video on one display leaves that display’s static wallpaper visible.
7. Check the settings keyboard order, focus indicators, file picker, library, both drop targets, mute and volume with an integrated adapter, and the tray actions. Exit Motile and confirm that the original Windows wallpaper remains visible.
