#include "settings.h"

#include <shlobj.h>
#include <limits.h>
#include <wchar.h>

namespace {

constexpr DWORD kPathChars = 32768;
constexpr wchar_t kIniName[] = L"lumen.ini";
constexpr wchar_t kProfileSection[] = L"Performance";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"Lumen";
wchar_t executable[kPathChars];
wchar_t ini[kPathChars];
bool canSave;

bool WriteOption(const wchar_t* section, const wchar_t* key, UINT number) {
    wchar_t value[12];
    return canSave && swprintf_s(value, L"%u", number) >= 0 && WritePrivateProfileStringW(section, key, value, ini);
}

bool PrepareIni() {
    if (wcscat_s(ini, kIniName)) return false;
    const HANDLE file = CreateFileW(ini, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool created = GetLastError() != ERROR_ALREADY_EXISTS;
    bool ready = true;
    if (created) {
        // Profile APIs preserve Unicode values when the INI starts with a UTF-16 BOM.
        constexpr WORD bom = 0xFEFF;
        DWORD bytes = 0;
        ready = WriteFile(file, &bom, sizeof(bom), &bytes, nullptr) && bytes == sizeof(bom);
    }
    CloseHandle(file);
    if (!ready && created) DeleteFileW(ini);
    return ready;
}

bool PrepareConfig() {
    const wchar_t* slash = wcsrchr(executable, L'\\');
    if (!slash) return false;
    const size_t prefix = static_cast<size_t>(slash - executable) + 1;
    if (wcsncpy_s(ini, executable, prefix) == 0 && PrepareIni()) return true;

    wchar_t appData[MAX_PATH];
    const HRESULT result = SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData);
    if (FAILED(result)) return false;
    if (wcscpy_s(ini, appData) || wcscat_s(ini, L"\\Lumen")) return false;
    if (!CreateDirectoryW(ini, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    return wcscat_s(ini, L"\\") == 0 && PrepareIni();
}

UINT ReadOption(const wchar_t* section, const wchar_t* key, UINT fallback) {
    wchar_t value[16];
    const DWORD length = GetPrivateProfileStringW(section, key, L"", value, ARRAYSIZE(value), ini);
    if (length == 0 || length >= ARRAYSIZE(value) - 1) return fallback;
    UINT number = 0;
    for (DWORD i = 0; i < length; ++i) {
        if (value[i] < L'0' || value[i] > L'9' || number > 1000) return fallback;
        number = number * 10 + static_cast<UINT>(value[i] - L'0');
    }
    return number;
}

bool TuneSection(const Settings& settings, wchar_t (&section)[48]) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(settings.videoPath, GetFileExInfoStandard, &info)) return false;
    UINT64 hash = 14695981039346656037ull;
    for (const wchar_t* ch = settings.videoPath; *ch; ++ch) {
        hash = (hash ^ static_cast<UINT64>(*ch)) * 1099511628211ull;
    }
    const DWORD fields[] = {info.nFileSizeHigh, info.nFileSizeLow, info.ftLastWriteTime.dwHighDateTime,
                            info.ftLastWriteTime.dwLowDateTime, settings.fps, static_cast<DWORD>(settings.resolution),
                            static_cast<DWORD>(settings.profile), static_cast<DWORD>(settings.fit)};
    for (DWORD value : fields) hash = (hash ^ value) * 1099511628211ull;
    return swprintf_s(section, L"VideoTune.%016llX", static_cast<unsigned long long>(hash)) >= 0;
}

Profile HardwareProfile() {
    DWORD bytes = 0;
    UINT cores = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    if (bytes > 0) {
        auto* data = static_cast<BYTE*>(HeapAlloc(GetProcessHeap(), 0, bytes));
        if (data) {
            if (GetLogicalProcessorInformationEx(RelationProcessorCore,
                    reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(data), &bytes)) {
                for (DWORD offset = 0; offset + 2 * sizeof(DWORD) <= bytes;) {
                    const auto* entry = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(data + offset);
                    if (entry->Size < 2 * sizeof(DWORD) || entry->Size > bytes - offset) break;
                    if (entry->Relationship == RelationProcessorCore) ++cores;
                    offset += entry->Size;
                }
            }
            HeapFree(GetProcessHeap(), 0, data);
        }
    }
    if (cores == 0) {
        SYSTEM_INFO info{};
        GetNativeSystemInfo(&info);
        cores = info.dwNumberOfProcessors;
    }

    ULONGLONG installedKiB = 0;
    if (!GetPhysicallyInstalledSystemMemory(&installedKiB)) {
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory)) installedKiB = memory.ullTotalPhys / 1024;
    }
    constexpr ULONGLONG fourGiB = 4ull * 1024 * 1024;
    return (cores <= 2 || (installedKiB != 0 && installedKiB <= fourGiB))
        ? Profile::Eco : Profile::Balanced;
}

void ApplyProfile(Settings& settings, Profile profile, bool firstRun) {
    settings.profile = profile;
    settings.fps = profile == Profile::Eco ? 15u : profile == Profile::Quality ? 60u : 30u;
    settings.resolution = profile == Profile::Eco && !firstRun ? Resolution::Medium : Resolution::Auto;
}

bool PersistProfile(const Settings& settings) {
    wchar_t options[80];
    const int length = swprintf_s(options, L"Profile=%u|FPS=%u|Resolution=%u|Engine=%u|",
                                  static_cast<UINT>(settings.profile), settings.fps,
                                  static_cast<UINT>(settings.resolution), static_cast<UINT>(settings.engine));
    if (length < 0) return false;
    for (int i = 0; i < length; ++i) {
        if (options[i] == L'|') options[i] = L'\0';
    }
    return canSave && WritePrivateProfileSectionW(kProfileSection, options, ini);
}

bool MakeRunCommand(wchar_t (&command)[261]) {
    // The Run key supports command lines up to 260 characters, excluding the terminator.
    if (executable[0] == L'\0' || wcslen(executable) + 2 > ARRAYSIZE(command) - 1) return false;
    return swprintf_s(command, L"\"%ls\"", executable) >= 0;
}

} // namespace

const wchar_t* ExecutablePath() {
    if (executable[0] == L'\0') {
        const DWORD length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
        if (length >= ARRAYSIZE(executable)) executable[0] = L'\0';
    }
    return executable;
}

bool LoadSettings(Settings& settings) {
    ExecutablePath();
    canSave = PrepareConfig();
    if (!canSave) {
        ApplyProfile(settings, HardwareProfile(), true);
        return false;
    }

    const UINT savedProfile = ReadOption(kProfileSection, L"Profile", UINT_MAX);
    const bool firstRun = savedProfile > static_cast<UINT>(Profile::Quality);
    ApplyProfile(settings, firstRun ? HardwareProfile() : static_cast<Profile>(savedProfile), firstRun);
    const UINT fps = ReadOption(kProfileSection, L"FPS", settings.fps);
    if (fps == 15 || fps == 24 || fps == 30 || fps == 60) settings.fps = fps;
    const UINT resolution = ReadOption(kProfileSection, L"Resolution", static_cast<UINT>(settings.resolution));
    if (resolution == 0 || resolution == 50 || resolution == 75 || resolution == 100) {
        settings.resolution = static_cast<Resolution>(resolution);
    }
    settings.muted = ReadOption(L"Playback", L"Muted", 1) != 0;
    const UINT engine = ReadOption(kProfileSection, L"Engine", 0);
    if (engine <= static_cast<UINT>(RenderEngine::Integrated)) settings.engine = static_cast<RenderEngine>(engine);
    const UINT volume = ReadOption(L"Playback", L"Volume", 100);
    if (volume <= 100) settings.volume = volume;
    const UINT fit = ReadOption(L"Playback", L"Fit", 0);
    if (fit <= static_cast<UINT>(FitMode::Center)) settings.fit = static_cast<FitMode>(fit);
    const DWORD pathLength = GetPrivateProfileStringW(L"Playback", L"Video", L"", settings.videoPath,
                                                      ARRAYSIZE(settings.videoPath), ini);
    if (pathLength >= ARRAYSIZE(settings.videoPath) - 1) settings.videoPath[0] = L'\0';
    return !firstRun || PersistProfile(settings);
}

bool SaveProfile(Settings& settings, Profile profile) {
    Settings updated = settings;
    ApplyProfile(updated, profile, false);
    if (settings.profile == profile && settings.fps == updated.fps && settings.resolution == updated.resolution) {
        return true;
    }
    if (!PersistProfile(updated)) return false;
    settings = updated;
    return true;
}

bool SaveMute(Settings& settings, bool muted) {
    if (settings.muted == muted) return true;
    if (!canSave || !WritePrivateProfileStringW(L"Playback", L"Muted", muted ? L"1" : L"0", ini)) {
        return false;
    }
    settings.muted = muted;
    return true;
}

bool SaveVideo(Settings& settings, const wchar_t* path) {
    if (wcscmp(settings.videoPath, path) == 0) return true;
    if (wcslen(path) >= ARRAYSIZE(settings.videoPath) - 1 || wcspbrk(path, L"\r\n\"")) return false;
    if (!canSave || !WritePrivateProfileStringW(L"Playback", L"Video", *path ? path : nullptr, ini)) return false;
    return wcscpy_s(settings.videoPath, path) == 0;
}

bool SaveFps(Settings& settings, UINT fps) {
    if (settings.fps == fps) return true;
    Settings updated = settings;
    updated.fps = fps;
    if (!PersistProfile(updated)) return false;
    settings.fps = fps;
    return true;
}

bool SaveResolution(Settings& settings, Resolution resolution) {
    if (settings.resolution == resolution) return true;
    Settings updated = settings;
    updated.resolution = resolution;
    if (!PersistProfile(updated)) return false;
    settings.resolution = resolution;
    return true;
}

bool SaveFit(Settings& settings, FitMode fit) {
    if (settings.fit == fit) return true;
    if (!WriteOption(L"Playback", L"Fit", static_cast<UINT>(fit))) return false;
    settings.fit = fit;
    return true;
}

bool SaveEngine(Settings& settings, RenderEngine engine) {
    if (settings.engine == engine) return true;
    if (!WriteOption(kProfileSection, L"Engine", static_cast<UINT>(engine))) return false;
    settings.engine = engine;
    return true;
}

bool SaveVolume(Settings& settings, UINT volume) {
    if (settings.volume == volume) return true;
    if (!WriteOption(L"Playback", L"Volume", volume)) return false;
    settings.volume = volume;
    return true;
}

Resolution EffectiveResolution(const Settings& settings) {
    return settings.resolution == Resolution::Auto ?
        (settings.profile == Profile::Eco ? Resolution::Low : Resolution::Full) : settings.resolution;
}

VideoTuning LoadVideoTuning(const Settings& settings) {
    VideoTuning result{settings.fps, EffectiveResolution(settings), RenderEngine::Cpu};
    wchar_t section[48];
    if (!canSave || !TuneSection(settings, section)) return result;
    const UINT fps = ReadOption(section, L"FPS", settings.fps);
    for (UINT rate : kFrameRates) if (fps == rate && fps <= settings.fps) result.fps = rate;
    const UINT resolution = ReadOption(section, L"Resolution", static_cast<UINT>(result.resolution));
    for (Resolution known : kResolutions) {
        if (resolution == static_cast<UINT>(known) && known != Resolution::Auto && resolution <= static_cast<UINT>(result.resolution)) {
            result.resolution = known;
        }
    }
    if (ReadOption(section, L"Engine", 1) == static_cast<UINT>(RenderEngine::Integrated)) result.engine = RenderEngine::Integrated;
    return result;
}

bool SaveVideoTuning(const Settings& settings, const VideoTuning& tuned) {
    wchar_t section[48];
    if (!canSave || !TuneSection(settings, section)) return false;
    const VideoTuning old = LoadVideoTuning(settings);
    if (old.fps == tuned.fps && old.resolution == tuned.resolution && old.engine == tuned.engine) return true;
    wchar_t values[80];
    const int length = swprintf_s(values, L"FPS=%u|Resolution=%u|Engine=%u|", tuned.fps,
                                  static_cast<UINT>(tuned.resolution), static_cast<UINT>(tuned.engine));
    if (length < 0) return false;
    for (int i = 0; i < length; ++i) if (values[i] == L'|') values[i] = L'\0';
    return WritePrivateProfileSectionW(section, values, ini) != FALSE;
}

bool StartsWithWindows() {
    wchar_t expected[261];
    wchar_t actual[261];
    DWORD bytes = sizeof(actual);
    return MakeRunCommand(expected) &&
        RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, actual, &bytes) == ERROR_SUCCESS &&
        CompareStringOrdinal(actual, -1, expected, -1, TRUE) == CSTR_EQUAL;
}

bool SetStartWithWindows(bool enabled) {
    if (!enabled) {
        const LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND;
    }
    if (StartsWithWindows()) return true;
    wchar_t command[261];
    return MakeRunCommand(command) &&
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, command,
                        static_cast<DWORD>((wcslen(command) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
