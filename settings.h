#pragma once

#include <windows.h>

enum class Profile : UINT { Eco, Balanced, Quality };
enum class Resolution : UINT { Auto, Full = 100, Medium = 75, Low = 50 };
enum class FitMode : UINT { Fill, Fit, Stretch, Center };
enum class RenderEngine : UINT { Auto, Cpu, Integrated };
enum class BatteryAction : UINT { Nothing, Limit, Pause };

enum PauseOption : UINT {
    PauseCovered = 1 << 0, PauseGaming = 1 << 1, PauseListed = 1 << 2, PauseLocked = 1 << 3,
    PauseDisplayOff = 1 << 4, PauseRemote = 1 << 5, PauseDeepIdle = 1 << 6
};

constexpr UINT kPauseOptions = PauseCovered | PauseGaming | PauseListed | PauseLocked |
                               PauseDisplayOff | PauseRemote | PauseDeepIdle;

struct PowerOptions {
    UINT rules = kPauseOptions;
    BatteryAction onBattery = BatteryAction::Nothing;
    BatteryAction onSaver = BatteryAction::Pause;
    wchar_t apps[1024]{};
};

constexpr DWORD kVideoPathChars = 32768;
constexpr UINT kLibraryCapacity = 64;
constexpr UINT kFrameRates[] = {15, 24, 30, 60};
constexpr Resolution kResolutions[] = {Resolution::Auto, Resolution::Full, Resolution::Medium, Resolution::Low};

struct Settings {
    Profile profile = Profile::Balanced;
    Resolution resolution = Resolution::Auto;
    UINT fps = 30;
    bool muted = true;
    FitMode fit = FitMode::Fill;
    RenderEngine engine = RenderEngine::Auto;
    UINT volume = 100;
    bool perMonitor = false;
    PowerOptions power;
    wchar_t videoPath[kVideoPathChars]{};
};

constexpr const wchar_t* kProfileNames[] = {L"Eco", L"Balanced", L"Quality"};

struct VideoTuning {
    UINT fps;
    Resolution resolution;
    RenderEngine engine;
};

Resolution EffectiveResolution(const Settings& settings);
VideoTuning LoadVideoTuning(const Settings& settings);
bool SaveVideoTuning(const Settings& settings, const VideoTuning& tuned);

bool LoadSettings(Settings& settings);
bool SaveProfile(Settings& settings, Profile profile);
bool SaveMute(Settings& settings, bool muted);
bool SaveVideo(Settings& settings, const wchar_t* path);
bool SaveMonitorMode(Settings& settings, bool perMonitor);
bool ReadMonitorVideo(UINT64 identity, wchar_t* path, DWORD capacity);
bool SaveMonitorVideo(UINT64 identity, const wchar_t* path);
const wchar_t* LibraryVideo(UINT slot);
UINT FindLibraryVideo(const wchar_t* path);
bool AddLibraryVideo(const wchar_t* path);
bool RemoveLibraryVideo(UINT slot);
void ReleaseLibrary();
bool SaveFps(Settings& settings, UINT fps);
bool SaveResolution(Settings& settings, Resolution resolution);
bool SaveFit(Settings& settings, FitMode fit);
bool SaveEngine(Settings& settings, RenderEngine engine);
bool SaveVolume(Settings& settings, UINT volume);
bool SavePowerOptions(Settings& settings, const PowerOptions& power);

const wchar_t* ExecutablePath();
bool StartsWithWindows();
bool SetStartWithWindows(bool enabled);
void MigrateLegacyStartup();
