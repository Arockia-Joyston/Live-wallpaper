#include "player.h"

#include "render_cpu.h"

#include <mferror.h>
#include <limits.h>
#include <new>
#include <string.h>
#include <wchar.h>

namespace {

constexpr LONGLONG kSecond = 10000000;
constexpr DWORD kHighResolutionTimer = 0x00000002;

struct Worker {
    HWND controller = nullptr;
    HANDLE thread = nullptr;
    HANDLE stop = nullptr;
    HANDLE changed = nullptr;
    SRWLOCK commandLock = SRWLOCK_INIT;
    SRWLOCK frameLock = SRWLOCK_INIT;
    Settings settings;
    UINT generation = 0;
    UINT frameGeneration = 0;
    bool paused = false;
    bool resumeIntegrated = false;
    DesktopTarget* targets = nullptr;
    UINT targetCount = 0;
    bool targetsSupplied = false;
    ULONGLONG nextGpuAttempt = 0;
    volatile LONG updateQueued = 0;
    CpuFrames frames;
    PlayerView view;
    ~Worker() { if (targets) HeapFree(GetProcessHeap(), 0, targets); }
};

// The worker owns this allocation until it has finished shutting down Media Foundation.
Worker* player;

enum class Decision { Continue, Reconfigure, Stop, Failed, Promote };
enum class TuneStep { Scale, Probe, ReduceFps };
enum class TuneAction { None, Scale, Probe, ReduceFps };

struct AutoTuning {
    TuneStep step = TuneStep::Scale;
    LONGLONG highSince = 0;
    LONGLONG average = 0;
    UINT64 dropped = 0;
    bool restored = false;

    TuneAction Observe(LONGLONG mediaClock, LONGLONG cost, LONGLONG interval, UINT lateDrops) {
        average = average ? (average * 3 + cost) / 4 : cost;
        dropped += lateDrops;
        if (average <= interval * 4 / 5 && !lateDrops) {
            highSince = 0;
            return TuneAction::None;
        }
        if (!highSince) highSince = mediaClock;
        if (mediaClock - highSince < (step == TuneStep::Scale ? 3 : 5) * kSecond) return TuneAction::None;
        highSince = 0;
        if (step == TuneStep::Scale) { step = TuneStep::Probe; return TuneAction::Scale; }
        if (step == TuneStep::Probe) { step = TuneStep::ReduceFps; return TuneAction::Probe; }
        return TuneAction::ReduceFps;
    }
};

void LowerFps(Settings& settings) {
    for (UINT i = ARRAYSIZE(kFrameRates) - 1; i > 0; --i) {
        if (settings.fps >= kFrameRates[i]) { settings.fps = kFrameRates[i - 1]; return; }
    }
}

void Remember(const Settings& requested, const Settings& active, RenderEngine engine) {
    if (requested.engine == RenderEngine::Auto &&
        !SaveVideoTuning(requested, {active.fps, EffectiveResolution(active), engine})) {
        OutputDebugStringW(L"Lumen: per-video tuning could not be saved\n");
    }
}

struct Timeline {
    LARGE_INTEGER frequency{};
    LONGLONG origin = 0;
    LONGLONG lastShown = 0;
    LONGLONG previousSlot = -1;
    bool started = false;

    LONGLONG Now() const {
        LARGE_INTEGER value{};
        QueryPerformanceCounter(&value);
        return value.QuadPart / frequency.QuadPart * kSecond +
            value.QuadPart % frequency.QuadPart * kSecond / frequency.QuadPart;
    }
};

void Notify(Worker& worker) {
    if (InterlockedExchange(&worker.updateQueued, 1) == 0 && !PostMessageW(worker.controller, kPlayerMessage, 0, 0)) {
        InterlockedExchange(&worker.updateQueued, 0);
    }
}

HANDLE FrameTimer() {
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel) {
        #pragma warning(suppress: 4191)
        const auto create = reinterpret_cast<decltype(&CreateWaitableTimerExW)>(
            GetProcAddress(kernel, "CreateWaitableTimerExW"));
        if (create) {
            const HANDLE high = create(nullptr, nullptr, kHighResolutionTimer, TIMER_MODIFY_STATE | SYNCHRONIZE);
            if (high) return high;
        }
    }
    return CreateWaitableTimerW(nullptr, FALSE, nullptr);
}

void Publish(Worker& worker, UINT generation, const PlayerView& view, bool clear) {
    AcquireSRWLockExclusive(&worker.frameLock);
    if (clear) worker.frames.Clear();
    worker.view = view;
    worker.frameGeneration = generation;
    ReleaseSRWLockExclusive(&worker.frameLock);
    Notify(worker);
}

Decision CheckCommand(Worker& worker, UINT generation, bool& paused) {
    if (WaitForSingleObject(worker.stop, 0) == WAIT_OBJECT_0) return Decision::Stop;
    AcquireSRWLockShared(&worker.commandLock);
    const bool current = worker.generation == generation;
    paused = worker.paused;
    ReleaseSRWLockShared(&worker.commandLock);
    return current ? Decision::Continue : Decision::Reconfigure;
}

Decision WaitUntil(Worker& worker, UINT generation, HANDLE timer, Timeline& clock, LONGLONG due,
                   IntegratedPlayback* gpu = nullptr) {
    const HANDLE events[] = {worker.stop, worker.changed, timer};
    for (;;) {
        bool paused = false;
        const Decision command = CheckCommand(worker, generation, paused);
        if (command != Decision::Continue) return command;
        if (paused) {
            const LONGLONG began = clock.Now();
            if (gpu && FAILED(gpu->Pause(true))) return Decision::Failed;
            if (clock.started) {
                // Preserve decoder state and the last frame. Return cold pages on the pause transition.
                const SIZE_T reclaim = static_cast<SIZE_T>(-1);
                SetProcessWorkingSetSize(GetCurrentProcess(), reclaim, reclaim);
            }
            do {
                const DWORD wait = WaitForMultipleObjects(2, events, FALSE, INFINITE);
                if (wait == WAIT_OBJECT_0) return Decision::Stop;
                if (wait != WAIT_OBJECT_0 + 1) return Decision::Failed;
                const Decision after = CheckCommand(worker, generation, paused);
                if (after != Decision::Continue) return after;
            } while (paused);
            if (gpu && FAILED(gpu->Pause(false))) return Decision::Failed;
            const LONGLONG elapsed = clock.Now() - began;
            if (clock.started) {
                clock.origin += elapsed;
                clock.lastShown += elapsed;
            }
            if (due) due += elapsed;
        }
        if (!due) return Decision::Continue;
        const LONGLONG remaining = due - clock.Now();
        if (remaining <= 0) return Decision::Continue;
        LARGE_INTEGER delay{};
        delay.QuadPart = -remaining;
        if (!SetWaitableTimer(timer, &delay, 0, nullptr, nullptr, FALSE)) return Decision::Failed;
        const DWORD wait = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0 + 2) continue;
        if (!CancelWaitableTimer(timer)) return Decision::Failed;
        if (wait == WAIT_OBJECT_0) return Decision::Stop;
        if (wait != WAIT_OBJECT_0 + 1) return Decision::Failed;
    }
}

HRESULT PlayCpu(Worker& worker, const Settings& requested, Settings& settings, UINT generation, HANDLE timer,
                Decision& exit, AutoTuning& tuning, GpuNotice notice, LONGLONG& position, VideoFormat& video) {
    Timeline clock;
    if (!QueryPerformanceFrequency(&clock.frequency) || !clock.frequency.QuadPart) return E_FAIL;
    exit = WaitUntil(worker, generation, timer, clock, 0);
    if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;

    CpuReader reader;
    HRESULT hr = reader.Open(settings.videoPath);
    if (FAILED(hr)) return hr;
    if (position > 0 && FAILED(reader.Seek(position))) {
        hr = reader.Rewind();
        if (FAILED(hr)) return hr;
        position = 0;
    }
    LONGLONG firstTimestamp = 0;
    LONGLONG cycleOffset = 0;
    LONGLONG cycleEnd = 0;
    LONGLONG overloadedSince = 0;
    LONGLONG renderLead = 0;
    UINT lateSkipped = 0;
    UINT emptyReads = 0;
    bool haveTimestamp = false;
    bool refreshFormat = false;

    for (;;) {
        const LONGLONG interval = (kSecond + settings.fps - 1) / settings.fps;
        exit = WaitUntil(worker, generation, timer, clock, 0);
        if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        MfPtr<IMFSample> sample;
        const LONGLONG decodeStarted = clock.Now();
        hr = reader.Read(flags, timestamp, sample);
        if (FAILED(hr)) return hr;
        refreshFormat |= (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0;
        if (sample.Get()) {
            emptyReads = 0;
            if (!haveTimestamp) {
                firstTimestamp = timestamp;
                haveTimestamp = true;
            }
            // Avoid arithmetic overflow on malformed timelines, including adversarial timestamp jumps.
            constexpr LONGLONG maxTimeline = LLONG_MAX / 120;
            if (timestamp <= -maxTimeline || timestamp >= maxTimeline || firstTimestamp <= -maxTimeline ||
                firstTimestamp >= maxTimeline || cycleOffset >= maxTimeline) return MF_E_INVALID_TIMESTAMP;
            const VideoFormat& format = reader.Format();
            video = format;
            LONGLONG duration = 0;
            if (FAILED(sample->GetSampleDuration(&duration)) || duration <= 0 || duration > 10 * kSecond) {
                duration = kSecond * format.rateDenominator / format.rateNumerator;
                if (duration <= 0 || duration > 10 * kSecond) duration = kSecond / 30;
            }
            const LONGLONG within = timestamp > firstTimestamp ? timestamp - firstTimestamp : 0;
            if (within + duration > cycleEnd) cycleEnd = within + duration;
            const LONGLONG mediaTime = cycleOffset + within;
            // Source timestamps are rounded to 100 ns. Allow two ticks of rounding at a cap boundary.
            const LONGLONG slot = (mediaTime + 2) * settings.fps / kSecond;
            if (slot > clock.previousSlot) {
                const LONGLONG now = clock.Now();
                if (!clock.started) { clock.origin = now; clock.started = true; }
                const LONGLONG mediaDue = clock.origin + mediaTime;
                if (clock.previousSlot >= 0 && now - mediaDue > interval && lateSkipped < 2 &&
                    !(flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                    ++lateSkipped;
                    if (!overloadedSince) overloadedSince = now;
                } else {
                    const LONGLONG earliest = clock.lastShown + interval;
                    const LONGLONG due = mediaDue > earliest ? mediaDue : earliest;
                    const LONGLONG decodeTime = now - decodeStarted;
                    exit = WaitUntil(worker, generation, timer, clock, due - renderLead);
                    if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
                    const LONGLONG renderStarted = clock.Now();
                    AcquireSRWLockExclusive(&worker.frameLock);
                    if (refreshFormat) worker.frames.Clear();
                    const bool ready = worker.frames.Render(sample.Get(), format, settings);
                    const LONGLONG rendered = clock.Now();
                    const LONGLONG renderTime = rendered - renderStarted;
                    const bool busy = lateSkipped != 0 || decodeTime + renderTime > interval * 4 / 5;
                    if (!busy) overloadedSince = 0;
                    else if (!overloadedSince) overloadedSince = rendered;
                    const UINT fps = static_cast<UINT>((static_cast<UINT64>(format.rateNumerator) + format.rateDenominator / 2) /
                                                        format.rateDenominator);
                    worker.view = {PlayerState::Playing, S_OK, static_cast<UINT>(format.aperture.right - format.aperture.left),
                                   static_cast<UINT>(format.aperture.bottom - format.aperture.top), fps, ready,
                                   overloadedSince != 0 && rendered - overloadedSince >= 3 * kSecond};
                    worker.view.gpuNotice = notice;
                    worker.view.effectiveFps = settings.fps;
                    worker.view.effectiveResolution = EffectiveResolution(settings);
                    worker.frameGeneration = generation;
                    ReleaseSRWLockExclusive(&worker.frameLock);
                    if (!ready) return MF_E_INVALIDMEDIATYPE;
                    // Prepare near the deadline and wait out any remaining time so rendering cost
                    // does not get added to every frame interval.
                    renderLead = (renderLead + renderTime * 3) / 4;
                    if (renderLead > interval / 2) renderLead = interval / 2;
                    const LONGLONG target = clock.origin + mediaTime;
                    const LONGLONG minimum = clock.lastShown + interval;
                    exit = WaitUntil(worker, generation, timer, clock, target > minimum ? target : minimum);
                    if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
                    Notify(worker);
                    clock.lastShown = clock.Now();
                    clock.previousSlot = slot;
                    position = timestamp > 0 ? timestamp : 0;
                    refreshFormat = false;
                    if (requested.engine == RenderEngine::Auto) {
                        const TuneAction action = tuning.Observe(rendered - clock.origin + 1, decodeTime + renderTime,
                                                                interval, lateSkipped);
                        if (action == TuneAction::Scale && !tuning.restored) {
                            const Resolution current = EffectiveResolution(settings);
                            settings.resolution = current == Resolution::Full ? Resolution::Medium : Resolution::Low;
                            refreshFormat = current != settings.resolution;
                            if (refreshFormat) Remember(requested, settings, RenderEngine::Cpu);
                        }
                        if (action == TuneAction::Probe && notice == GpuNotice::None &&
                            GetTickCount64() >= worker.nextGpuAttempt) {
                            exit = Decision::Promote;
                            return S_OK;
                        }
                        if (action == TuneAction::Probe || action == TuneAction::ReduceFps) {
                            const UINT old = settings.fps;
                            LowerFps(settings);
                            if (old != settings.fps) {
                                tuning.average = 0;
                                clock.previousSlot = (mediaTime + 2) * settings.fps / kSecond;
                                Remember(requested, settings, RenderEngine::Cpu);
                            }
                        }
                    }
                    lateSkipped = 0;
                }
            }
        } else if (++emptyReads > 1024) {
            return MF_E_INVALIDMEDIATYPE;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (!haveTimestamp || cycleEnd <= 0) return MF_E_INVALIDMEDIATYPE;
            sample.Reset();
            hr = reader.Rewind();
            if (FAILED(hr)) return hr;
            cycleOffset += cycleEnd;
            cycleEnd = 0;
            haveTimestamp = false;
        }
    }
}

HRESULT BindTargets(Worker& worker, IntegratedPlayback& gpu, const Settings& settings, const VideoFormat& video) {
    AcquireSRWLockShared(&worker.commandLock);
    const bool supplied = worker.targetsSupplied;
    const UINT count = worker.targetCount;
    auto* targets = supplied && count ? static_cast<DesktopTarget*>(HeapAlloc(GetProcessHeap(), 0, count * sizeof(DesktopTarget))) : nullptr;
    if (targets) memcpy(targets, worker.targets, count * sizeof(DesktopTarget));
    ReleaseSRWLockShared(&worker.commandLock);
    if (!supplied) return S_FALSE;
    if (!targets) return E_FAIL;
    const HRESULT hr = gpu.Bind(targets, count, settings, video);
    HeapFree(GetProcessHeap(), 0, targets);
    return hr;
}

void UpdateGpuView(Worker& worker, UINT generation, const Settings& settings, const VideoFormat& video,
                   const wchar_t* name, bool presented) {
    AcquireSRWLockExclusive(&worker.frameLock);
    if (presented && !worker.view.integrated) worker.frames.Clear();
    worker.view.wantsGpuTargets = true;
    if (presented) {
        worker.view.state = PlayerState::Playing;
        worker.view.error = S_OK;
        worker.view.hasFrame = true;
        worker.view.integrated = true;
        worker.view.tooHeavy = false;
        worker.view.gpuNotice = GpuNotice::None;
        worker.view.width = static_cast<UINT>(video.aperture.right - video.aperture.left);
        worker.view.height = static_cast<UINT>(video.aperture.bottom - video.aperture.top);
        worker.view.fps = static_cast<UINT>((static_cast<UINT64>(video.rateNumerator) + video.rateDenominator / 2) / video.rateDenominator);
        worker.view.effectiveFps = settings.fps;
        worker.view.effectiveResolution = EffectiveResolution(settings);
        wcscpy_s(worker.view.adapter, name);
    }
    worker.frameGeneration = generation;
    ReleaseSRWLockExclusive(&worker.frameLock);
    Notify(worker);
}

HRESULT PlayIntegrated(Worker& worker, const Settings& requested, const Settings& settings, UINT generation, HANDLE timer,
                       const VideoFormat& video, Decision& exit, GpuNotice& notice, LONGLONG& position) {
    Timeline clock;
    if (!QueryPerformanceFrequency(&clock.frequency) || !clock.frequency.QuadPart) return E_FAIL;
    exit = WaitUntil(worker, generation, timer, clock, 0);
    if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
    IntegratedPlayback gpu;
    HRESULT hr = gpu.Open(settings, video, position);
    if (FAILED(hr)) { notice = gpu.Failure(); return hr; }
    clock.origin = clock.Now();
    clock.started = true;
    const LONGLONG interval = (kSecond + settings.fps - 1) / settings.fps;
    LONGLONG counterAt = 0;
    LONGLONG confirmedAt = 0;
    LONGLONG frameAt = 0;
    bool verified = false;
    bool bound = false;
    bool presented = false;
    for (;;) {
        exit = WaitUntil(worker, generation, timer, clock, clock.lastShown + interval, &gpu);
        if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
        clock.lastShown = clock.Now();
        const LONGLONG elapsed = clock.lastShown - clock.origin;
        if (verified && !bound) {
            hr = BindTargets(worker, gpu, settings, video);
            if (FAILED(hr)) {
                notice = hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ? GpuNotice::NoAdapter : GpuNotice::Device;
                return hr;
            }
            bound = hr == S_OK;
        }
        if (presented) {
            AcquireSRWLockShared(&worker.commandLock);
            const bool mute = worker.settings.muted;
            const UINT volume = worker.settings.volume;
            ReleaseSRWLockShared(&worker.commandLock);
            hr = gpu.Audio(mute, volume);
            if (FAILED(hr)) { notice = GpuNotice::Device; return hr; }
        }
        hr = gpu.Frame();
        if (FAILED(hr)) { position = gpu.Position(); notice = gpu.Failure(); return hr; }
        if (hr == S_OK) {
            frameAt = elapsed;
            if (bound && !presented) {
                presented = true;
                UpdateGpuView(worker, generation, settings, video, gpu.Name(), true);
                Remember(requested, settings, RenderEngine::Integrated);
            }
        }
        if (elapsed - counterAt >= (verified ? 2 * kSecond : kSecond / 4)) {
            counterAt = elapsed;
            bool advanced = false;
            hr = gpu.VerifyDecode(advanced);
            if (FAILED(hr) && verified) { position = gpu.Position(); notice = gpu.Failure(); return hr; }
            if (advanced) confirmedAt = elapsed;
            if (advanced && frameAt && !verified) {
                verified = true;
                UpdateGpuView(worker, generation, settings, video, gpu.Name(), false);
            }
        }
        if ((!verified && elapsed >= 4 * kSecond) || elapsed - frameAt >= 5 * kSecond ||
            (verified && elapsed - confirmedAt >= 4 * kSecond)) {
            position = gpu.Position();
            notice = GpuNotice::Decoder;
            return MF_E_TOPO_CODEC_NOT_FOUND;
        }
    }
}

HRESULT PlaySelection(Worker& worker, const Settings& requested, UINT generation, HANDLE timer, Decision& exit,
                      bool resumeIntegrated) {
    if (!IsLocalMp4Path(requested.videoPath)) return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    Settings settings = requested;
    AutoTuning tuning;
    if (requested.engine == RenderEngine::Auto) {
        const VideoTuning saved = LoadVideoTuning(requested);
        tuning.restored = saved.resolution != EffectiveResolution(requested) || saved.engine == RenderEngine::Integrated;
        settings.fps = saved.fps;
        settings.resolution = saved.resolution;
    }

    LONGLONG position = 0;
    GpuNotice notice = GpuNotice::None;
    VideoFormat video;
    bool gpuRequested = requested.engine == RenderEngine::Integrated;
    if (gpuRequested && !resumeIntegrated && GetTickCount64() < worker.nextGpuAttempt) {
        gpuRequested = false;
        notice = GpuNotice::Cooldown;
    }
    if (gpuRequested) {
        CpuReader probe;
        const HRESULT opened = probe.Open(settings.videoPath);
        if (FAILED(opened)) return opened;
        video = probe.Format();
    }
    if (!gpuRequested) {
        const HRESULT played = PlayCpu(worker, requested, settings, generation, timer, exit, tuning, notice, position, video);
        if (exit != Decision::Promote) return played;
    }

    worker.nextGpuAttempt = GetTickCount64() + 60000;
    HRESULT played = PlayIntegrated(worker, requested, settings, generation, timer, video, exit, notice, position);
    if (LostIntegratedDevice(played)) {
        played = PlayIntegrated(worker, requested, settings, generation, timer, video, exit, notice, position);
    }
    CoFreeUnusedLibrariesEx(0, 0);
    if (SUCCEEDED(played) || exit == Decision::Reconfigure || exit == Decision::Stop) return played;
    if (notice == GpuNotice::None) notice = GpuNotice::Device;
    if (requested.engine == RenderEngine::Auto) LowerFps(settings);
    Remember(requested, settings, RenderEngine::Cpu);
    PlayerView fallback{PlayerState::Opening};
    fallback.gpuNotice = notice;
    Publish(worker, generation, fallback, true);
    return PlayCpu(worker, requested, settings, generation, timer, exit, tuning, notice, position, video);
}

DWORD WINAPI PlaybackThread(void* parameter) {
    auto& worker = *static_cast<Worker*>(parameter);
    const HANDLE currentThread = GetCurrentThread();
    if (!SetThreadPriority(currentThread, THREAD_MODE_BACKGROUND_BEGIN)) {
        SetThreadPriority(currentThread, THREAD_PRIORITY_BELOW_NORMAL);
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    const HANDLE timer = FrameTimer();
    const HRESULT initialization = FAILED(com) ? com : timer ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    const HANDLE events[] = {worker.stop, worker.changed};
    UINT applied = 0;
    for (;;) {
        const DWORD wait = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE);
        if (wait != WAIT_OBJECT_0 + 1) break;

        Settings settings;
        AcquireSRWLockShared(&worker.commandLock);
        const UINT generation = worker.generation;
        const bool resumeIntegrated = worker.resumeIntegrated;
        settings = worker.settings;
        ReleaseSRWLockShared(&worker.commandLock);
        if (generation == applied) continue;
        applied = generation;

        const bool selected = settings.videoPath[0] != L'\0';
        Publish(worker, generation, {selected ? PlayerState::Opening : PlayerState::Idle}, true);
        if (!selected) continue;
        Decision exit = Decision::Continue;
        const HRESULT hr = FAILED(initialization) ? initialization : PlaySelection(worker, settings, generation, timer, exit, resumeIntegrated);
        if (exit == Decision::Stop) break;
        if (FAILED(hr)) Publish(worker, generation, {PlayerState::Failed, hr}, true);
        if (exit == Decision::Reconfigure) SetEvent(worker.changed);
    }

    AcquireSRWLockExclusive(&worker.frameLock);
    worker.frames.Clear();
    ReleaseSRWLockExclusive(&worker.frameLock);
    if (timer) CloseHandle(timer);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

Worker* CreateWorker(HWND controller) {
    auto* worker = new (std::nothrow) Worker{};
    if (!worker) return nullptr;
    worker->controller = controller;
    worker->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    worker->changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (worker->stop && worker->changed) worker->thread = CreateThread(nullptr, 0, PlaybackThread, worker, 0, nullptr);
    if (worker->thread) return worker;
    if (worker->stop) CloseHandle(worker->stop);
    if (worker->changed) CloseHandle(worker->changed);
    delete worker;
    return nullptr;
}

} // namespace

bool ConfigurePlayer(HWND controller, const Settings& settings, bool paused, bool resumeIntegrated) {
    if (!player && !settings.videoPath[0]) return true;
    if (!player) player = CreateWorker(controller);
    if (!player) return false;
    AcquireSRWLockExclusive(&player->commandLock);
    player->settings = settings;
    ++player->generation;
    player->paused = paused;
    player->resumeIntegrated = resumeIntegrated;
    if (player->targets) HeapFree(GetProcessHeap(), 0, player->targets);
    player->targets = nullptr;
    player->targetCount = 0;
    player->targetsSupplied = false;
    ReleaseSRWLockExclusive(&player->commandLock);
    return SetEvent(player->changed) != FALSE;
}

void SetPlayerPaused(bool paused) {
    if (!player) return;
    AcquireSRWLockExclusive(&player->commandLock);
    player->paused = paused;
    ReleaseSRWLockExclusive(&player->commandLock);
    SetEvent(player->changed);
}

void SetPlayerAudio(bool muted, UINT volume) {
    if (!player) return;
    AcquireSRWLockExclusive(&player->commandLock);
    player->settings.muted = muted;
    player->settings.volume = volume;
    ReleaseSRWLockExclusive(&player->commandLock);
    SetEvent(player->changed);
}

void SetPlayerTargets(DesktopTarget* targets, UINT count) {
    if (!player) {
        if (targets) HeapFree(GetProcessHeap(), 0, targets);
        return;
    }
    AcquireSRWLockExclusive(&player->commandLock);
    if (player->targets) HeapFree(GetProcessHeap(), 0, player->targets);
    player->targets = targets;
    player->targetCount = count;
    player->targetsSupplied = true;
    ReleaseSRWLockExclusive(&player->commandLock);
    SetEvent(player->changed);
}

PlayerView ReadPlayerView() {
    if (!player) return {};
    InterlockedExchange(&player->updateQueued, 0);
    AcquireSRWLockShared(&player->frameLock);
    const PlayerView view = player->frameGeneration == player->generation ? player->view : PlayerView{PlayerState::Opening};
    ReleaseSRWLockShared(&player->frameLock);
    return view;
}

bool PaintPlayerFrame(HDC dc, const RECT& area, LONG width, LONG height) {
    if (!player) return false;
    AcquireSRWLockShared(&player->frameLock);
    const bool painted = player->view.hasFrame && player->frameGeneration == player->generation &&
                         player->frames.Paint(dc, area, width, height);
    ReleaseSRWLockShared(&player->frameLock);
    return painted;
}

bool StopPlayer() {
    if (!player) return true;
    Worker* worker = player;
    player = nullptr;
    SetEvent(worker->stop);
    if (WaitForSingleObject(worker->thread, 2000) != WAIT_OBJECT_0) return false;
    CloseHandle(worker->thread);
    CloseHandle(worker->changed);
    CloseHandle(worker->stop);
    delete worker;
    return true;
}
