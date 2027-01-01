#include "player.h"

#include "gpu_select.h"
#include "render_cpu.h"

#include <mferror.h>
#include <limits.h>
#include <new>
#include <psapi.h>
#include <string.h>
#include <wchar.h>

namespace {

constexpr LONGLONG kSecond = 10000000;
constexpr DWORD kHighResolutionTimer = 0x00000002;

struct Worker {
    Worker* next = nullptr;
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
    bool limitFps = false;
    bool idleRequested = false;
    bool resumeIntegrated = false;
    bool covered = false;
    bool allowAudio = true;
    bool allowGpu = true;
    GpuNotice initialNotice = GpuNotice::None;
    DesktopTarget layout[kMaxDisplays]{};
    UINT layoutCount = 0;
    DesktopTarget* targets = nullptr;
    UINT targetCount = 0;
    bool targetsSupplied = false;
    UINT targetRevision = 0;
    UINT boundRevision = 0;
    ULONGLONG nextGpuAttempt = 0;
    volatile LONG updateQueued = 0;
    CpuFrames frames;
    PlayerView view;
    volatile LONG references = 2;
    ~Worker() {
        if (targets) HeapFree(GetProcessHeap(), 0, targets);
        if (thread) CloseHandle(thread);
        if (changed) CloseHandle(changed);
        if (stop) CloseHandle(stop);
    }
};

// The worker owns this allocation until it has finished shutting down Media Foundation.
Worker* player;
volatile LONG integratedActive;

void ReleaseWorker(Worker* worker) { if (!InterlockedDecrement(&worker->references)) delete worker; }

bool RoutesMonitor(const Worker& worker, HMONITOR monitor) {
    if (!monitor || !worker.layoutCount) return true;
    for (UINT i = 0; i < worker.layoutCount; ++i) if (worker.layout[i].monitor == monitor) return true;
    return false;
}

enum class Decision { Continue, Reconfigure, Stop, Failed, Promote, DeepIdle };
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
        OutputDebugStringW(L"Motile: per-video tuning could not be saved\n");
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

Decision CheckCommand(Worker& worker, UINT generation, bool& paused, bool acceptIdle = false) {
    if (WaitForSingleObject(worker.stop, 0) == WAIT_OBJECT_0) return Decision::Stop;
    AcquireSRWLockShared(&worker.commandLock);
    const bool current = worker.generation == generation;
    paused = worker.paused || worker.covered;
    const bool idle = worker.paused && worker.idleRequested;
    ReleaseSRWLockShared(&worker.commandLock);
    if (!current) return Decision::Reconfigure;
    return acceptIdle && idle ? Decision::DeepIdle : Decision::Continue;
}

UINT FrameCap(Worker& worker, UINT preferred) {
    AcquireSRWLockShared(&worker.commandLock);
    const bool limited = worker.limitFps;
    ReleaseSRWLockShared(&worker.commandLock);
    return limited && preferred > 15 ? 15u : preferred;
}

HRESULT SyncGpuTargets(Worker& worker, IntegratedPlayback& gpu);

Decision AwaitResume(Worker& worker, UINT generation, IntegratedPlayback* gpu = nullptr) {
    const HANDLE events[] = {worker.stop, worker.changed};
    for (;;) {
        bool paused = false;
        const Decision command = CheckCommand(worker, generation, paused);
        if (command != Decision::Continue) return command;
        if (gpu && FAILED(SyncGpuTargets(worker, *gpu))) return Decision::Failed;
        if (!paused) return Decision::Continue;
        const DWORD wait = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0) return Decision::Stop;
        if (wait != WAIT_OBJECT_0 + 1) return Decision::Failed;
    }
}

void PublishDeepIdle(Worker& worker) {
    AcquireSRWLockExclusive(&worker.frameLock);
    worker.view.deepIdle = true;
    ReleaseSRWLockExclusive(&worker.frameLock);
    EmptyWorkingSet(GetCurrentProcess());
    Notify(worker);
}

Decision WaitUntil(Worker& worker, UINT generation, HANDLE timer, Timeline& clock, LONGLONG due,
                   IntegratedPlayback* gpu = nullptr) {
    const HANDLE events[] = {worker.stop, worker.changed, timer};
    for (;;) {
        bool paused = false;
        const Decision command = CheckCommand(worker, generation, paused, true);
        if (command != Decision::Continue) return command;
        if (gpu && FAILED(SyncGpuTargets(worker, *gpu))) return Decision::Failed;
        if (paused) {
            const LONGLONG began = clock.Now();
            if (gpu && FAILED(gpu->Pause(true))) return Decision::Failed;
            AcquireSRWLockShared(&worker.commandLock);
            const bool trim = worker.paused;
            ReleaseSRWLockShared(&worker.commandLock);
            if (clock.started && trim) {
                // Preserve decoder state and the last frame. Return cold pages on the pause transition.
                const SIZE_T reclaim = static_cast<SIZE_T>(-1);
                SetProcessWorkingSetSize(GetCurrentProcess(), reclaim, reclaim);
            }
            do {
                const DWORD wait = WaitForMultipleObjects(2, events, FALSE, INFINITE);
                if (wait == WAIT_OBJECT_0) return Decision::Stop;
                if (wait != WAIT_OBJECT_0 + 1) return Decision::Failed;
                const Decision after = CheckCommand(worker, generation, paused, true);
                if (after != Decision::Continue) return after;
                if (gpu && FAILED(SyncGpuTargets(worker, *gpu))) return Decision::Failed;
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

HRESULT PlayCpuRound(Worker& worker, const Settings& requested, Settings& settings, UINT generation, HANDLE timer,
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
    LONGLONG resumeAt = position;
    LONGLONG firstTimestamp = 0;
    LONGLONG cycleOffset = 0;
    LONGLONG cycleEnd = 0;
    LONGLONG overloadedSince = 0;
    LONGLONG renderLead = 0;
    UINT lateSkipped = 0;
    UINT emptyReads = 0;
    bool haveTimestamp = false;
    bool refreshFormat = false;
    UINT previousCap = 0;

    for (;;) {
        exit = WaitUntil(worker, generation, timer, clock, 0);
        if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
        const UINT cap = FrameCap(worker, settings.fps);
        const LONGLONG interval = (kSecond + cap - 1) / cap;
        if (previousCap != cap) {
            clock.previousSlot = -1;
            previousCap = cap;
            tuning.highSince = 0;
        }
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        MfPtr<IMFSample> sample;
        const LONGLONG decodeStarted = clock.Now();
        hr = reader.Read(flags, timestamp, sample);
        if (FAILED(hr)) return hr;
        refreshFormat |= (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0;
        if (sample.Get()) {
            emptyReads = 0;
            if (resumeAt > timestamp && !(flags & MF_SOURCE_READERF_ENDOFSTREAM)) continue;
            resumeAt = 0;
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
            const LONGLONG slot = (mediaTime + 2) * cap / kSecond;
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
                    AcquireSRWLockShared(&worker.commandLock);
                    worker.frames.ApplyCoverage(worker.targets, worker.targetCount);
                    ReleaseSRWLockShared(&worker.commandLock);
                    const bool ready = worker.frames.Render(sample.Get(), format, settings, worker.layout, worker.layoutCount);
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
                    worker.view.effectiveFps = cap;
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
                    if (requested.engine == RenderEngine::Auto && cap == settings.fps) {
                        const TuneAction action = tuning.Observe(rendered - clock.origin + 1, decodeTime + renderTime,
                                                                interval, lateSkipped);
                        if (action == TuneAction::Scale && !tuning.restored) {
                            const Resolution current = EffectiveResolution(settings);
                            settings.resolution = current == Resolution::Full ? Resolution::Medium : Resolution::Low;
                            refreshFormat = current != settings.resolution;
                            if (refreshFormat) Remember(requested, settings, RenderEngine::Cpu);
                        }
                        if (action == TuneAction::Probe && worker.allowGpu && notice == GpuNotice::None &&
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
            if (!haveTimestamp && resumeAt > 0) {
                resumeAt = 0;
                hr = reader.Rewind();
                if (FAILED(hr)) return hr;
                continue;
            }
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

HRESULT PlayCpu(Worker& worker, const Settings& requested, Settings& settings, UINT generation, HANDLE timer,
                Decision& exit, AutoTuning& tuning, GpuNotice notice, LONGLONG& position, VideoFormat& video) {
    for (;;) {
        const HRESULT result = PlayCpuRound(worker, requested, settings, generation, timer, exit, tuning, notice, position, video);
        if (exit != Decision::DeepIdle) return result;
        PublishDeepIdle(worker);
        exit = AwaitResume(worker, generation);
        if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
    }
}

HRESULT BindTargets(Worker& worker, IntegratedPlayback& gpu, const Settings& settings, const VideoFormat& video) {
    AcquireSRWLockShared(&worker.commandLock);
    const bool supplied = worker.targetsSupplied;
    const UINT count = worker.targetCount;
    const UINT revision = worker.targetRevision;
    auto* targets = supplied && count ? static_cast<DesktopTarget*>(HeapAlloc(GetProcessHeap(), 0, count * sizeof(DesktopTarget))) : nullptr;
    if (targets) memcpy(targets, worker.targets, count * sizeof(DesktopTarget));
    ReleaseSRWLockShared(&worker.commandLock);
    if (!supplied) return S_FALSE;
    if (!targets) return E_FAIL;
    const HRESULT hr = gpu.Bind(targets, count, settings, video);
    if (SUCCEEDED(hr)) worker.boundRevision = revision;
    HeapFree(GetProcessHeap(), 0, targets);
    return hr;
}

HRESULT SyncGpuTargets(Worker& worker, IntegratedPlayback& gpu) {
    if (!gpu.HasTargets()) return S_FALSE;
    AcquireSRWLockShared(&worker.commandLock);
    const UINT revision = worker.targetRevision;
    const UINT count = worker.targetCount;
    if (revision == worker.boundRevision || !count) {
        ReleaseSRWLockShared(&worker.commandLock);
        return S_FALSE;
    }
    auto* targets = static_cast<DesktopTarget*>(HeapAlloc(GetProcessHeap(), 0, count * sizeof(DesktopTarget)));
    if (targets) memcpy(targets, worker.targets, count * sizeof(DesktopTarget));
    ReleaseSRWLockShared(&worker.commandLock);
    if (!targets) return E_OUTOFMEMORY;
    const HRESULT result = gpu.Rebind(targets, count);
    HeapFree(GetProcessHeap(), 0, targets);
    if (SUCCEEDED(result)) worker.boundRevision = revision;
    return result;
}

void UpdateGpuView(Worker& worker, UINT generation, const Settings& settings, const VideoFormat& video,
                   const wchar_t* name, bool presented, UINT cap) {
    AcquireSRWLockExclusive(&worker.frameLock);
    if (presented && !worker.view.integrated) worker.frames.Clear();
    worker.view.wantsGpuTargets = true;
    if (presented) {
        worker.view.state = PlayerState::Playing;
        worker.view.error = S_OK;
        worker.view.hasFrame = true;
        worker.view.integrated = true;
        worker.view.deepIdle = false;
        worker.view.tooHeavy = false;
        worker.view.gpuNotice = GpuNotice::None;
        worker.view.width = static_cast<UINT>(video.aperture.right - video.aperture.left);
        worker.view.height = static_cast<UINT>(video.aperture.bottom - video.aperture.top);
        worker.view.fps = static_cast<UINT>((static_cast<UINT64>(video.rateNumerator) + video.rateDenominator / 2) / video.rateDenominator);
        worker.view.effectiveFps = cap;
        worker.view.effectiveResolution = EffectiveResolution(settings);
        wcscpy_s(worker.view.adapter, name);
    }
    worker.frameGeneration = generation;
    ReleaseSRWLockExclusive(&worker.frameLock);
    Notify(worker);
}

HRESULT PlayIntegrated(Worker& worker, const Settings& requested, const Settings& settings, UINT generation, HANDLE timer,
                       const VideoFormat& video, Decision& exit, GpuNotice& notice, LONGLONG& position, bool& topologyReset) {
    topologyReset = false;
    Timeline clock;
    if (!QueryPerformanceFrequency(&clock.frequency) || !clock.frequency.QuadPart) return E_FAIL;
    exit = WaitUntil(worker, generation, timer, clock, 0);
    if (exit == Decision::DeepIdle) {
        PublishDeepIdle(worker);
        exit = AwaitResume(worker, generation);
    }
    if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
    IntegratedPlayback gpu;
    HRESULT hr = gpu.Open(settings, video, position);
    if (FAILED(hr)) { notice = gpu.Failure(); return hr; }
    clock.origin = clock.Now();
    clock.started = true;
    LONGLONG counterAt = 0;
    LONGLONG confirmedAt = 0;
    LONGLONG frameAt = 0;
    bool verified = false;
    bool bound = false;
    bool presented = false;
    UINT reportedCap = 0;
    for (;;) {
        const UINT cap = FrameCap(worker, settings.fps);
        const LONGLONG interval = (kSecond + cap - 1) / cap;
        exit = WaitUntil(worker, generation, timer, clock, clock.lastShown + interval, &gpu);
        if (exit == Decision::DeepIdle) {
            position = gpu.Position();
            gpu.ReleaseDecoder();
            PublishDeepIdle(worker);
            exit = AwaitResume(worker, generation, &gpu);
            if (exit != Decision::Continue) return exit == Decision::Failed ? E_FAIL : S_OK;
            hr = gpu.ResumeDecoder(settings, video, position);
            if (FAILED(hr)) { notice = gpu.Failure(); return hr; }
            clock.origin = clock.Now();
            clock.lastShown = 0;
            counterAt = confirmedAt = frameAt = 0;
            verified = presented = false;
            continue;
        }
        if (exit == Decision::Failed && gpu.TopologyReset()) {
            topologyReset = true;
            return DXGI_ERROR_DEVICE_RESET;
        }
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
            const bool mute = worker.settings.muted || !worker.allowAudio;
            const UINT volume = worker.settings.volume;
            ReleaseSRWLockShared(&worker.commandLock);
            hr = gpu.Audio(mute, volume);
            if (FAILED(hr)) { notice = GpuNotice::Device; return hr; }
        }
        hr = gpu.Frame(!verified);
        if (FAILED(hr)) {
            position = gpu.Position();
            topologyReset = gpu.TopologyReset();
            notice = gpu.Failure();
            return hr;
        }
        if (hr == S_OK) {
            frameAt = elapsed;
            if (verified && bound && (!presented || reportedCap != cap)) {
                presented = true;
                reportedCap = cap;
                UpdateGpuView(worker, generation, settings, video, gpu.Name(), true, cap);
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
                UpdateGpuView(worker, generation, settings, video, gpu.Name(), false, cap);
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
    GpuNotice notice = worker.initialNotice;
    VideoFormat video;
    bool gpuRequested = worker.allowGpu && requested.engine == RenderEngine::Integrated;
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

    bool topologyReset = false;
    HRESULT played = DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
    if (!InterlockedCompareExchange(&integratedActive, 1, 0)) {
        played = PlayIntegrated(worker, requested, settings, generation, timer, video, exit, notice, position, topologyReset);
        if (!topologyReset && LostIntegratedDevice(played)) {
            played = PlayIntegrated(worker, requested, settings, generation, timer, video, exit, notice, position, topologyReset);
        }
        CoFreeUnusedLibrariesEx(0, 0);
        InterlockedExchange(&integratedActive, 0);
    }
    if (SUCCEEDED(played) || exit == Decision::Reconfigure || exit == Decision::Stop) return played;
    if (!topologyReset) {
        worker.nextGpuAttempt = GetTickCount64() + 60000;
        if (notice == GpuNotice::None) notice = GpuNotice::Device;
        if (requested.engine == RenderEngine::Auto) LowerFps(settings);
        Remember(requested, settings, RenderEngine::Cpu);
    } else {
        notice = GpuNotice::None;
    }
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
        settings.muted |= !worker.allowAudio;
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
    ReleaseWorker(&worker);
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
    delete worker;
    return nullptr;
}

} // namespace

namespace {

struct RouteGroup {
    const wchar_t* path = nullptr;
    UINT mask = 0;
    bool primary = false;
};

bool SamePath(const wchar_t* a, const wchar_t* b) {
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

bool SameLayout(const Worker& worker, const PlayerRoute* routes, UINT count, UINT mask) {
    UINT index = 0;
    for (UINT i = 0; i < count; ++i) {
        if (!(mask & (1u << i))) continue;
        if (index >= worker.layoutCount) return false;
        const auto& before = worker.layout[index++];
        const auto& after = routes[i].display;
        if (before.monitor != after.monitor || before.width != after.width || before.height != after.height) return false;
    }
    return index == worker.layoutCount;
}

bool ChangeSelection(Worker& worker, const Settings& settings, const wchar_t* path,
                     bool paused, bool resumeIntegrated, bool limitFps, GpuNotice initialNotice, bool resetGpuCooldown) {
    AcquireSRWLockExclusive(&worker.commandLock);
    worker.settings = settings;
    wcscpy_s(worker.settings.videoPath, path);
    ++worker.generation;
    worker.paused = paused;
    worker.covered = false;
    worker.limitFps = limitFps;
    worker.idleRequested = false;
    worker.resumeIntegrated = resumeIntegrated;
    worker.initialNotice = initialNotice;
    if (resetGpuCooldown) worker.nextGpuAttempt = 0;
    if (worker.targets) HeapFree(GetProcessHeap(), 0, worker.targets);
    worker.targets = nullptr;
    worker.targetCount = 0;
    worker.targetsSupplied = false;
    ++worker.targetRevision;
    ReleaseSRWLockExclusive(&worker.commandLock);
    return SetEvent(worker.changed) != FALSE;
}

template<class Predicate>
UINT PickGpuGroup(const RouteGroup* groups, UINT groupCount, const PlayerRoute* routes, UINT routeCount, Predicate&& eligible) {
    for (UINT pass = 0; pass < 2; ++pass) {
        for (UINT g = 0; g < groupCount; ++g) {
            if ((pass == 0) != groups[g].primary) continue;
            bool ok = true;
            for (UINT i = 0; i < routeCount && ok; ++i) {
                if (groups[g].mask & (1u << i)) ok = eligible(routes[i].display.monitor);
            }
            if (ok) return g;
        }
    }
    return kMaxDisplays;
}

Worker* MonitorWorker(HMONITOR monitor) {
    for (Worker* worker = player; worker; worker = worker->next) if (RoutesMonitor(*worker, monitor)) return worker;
    return nullptr;
}

PlayerView GroupView(Worker& worker) {
    AcquireSRWLockShared(&worker.frameLock);
    const PlayerView view = worker.frameGeneration == worker.generation ? worker.view : PlayerView{PlayerState::Opening};
    ReleaseSRWLockShared(&worker.frameLock);
    return view;
}

} // namespace

bool ConfigurePlayer(HWND controller, const Settings& settings, bool paused, bool resumeIntegrated,
                     bool limitFps, bool resetGpuCooldown) {
    return ConfigurePlayers(controller, settings, nullptr, 0, paused, resumeIntegrated, limitFps, resetGpuCooldown);
}

bool ConfigurePlayers(HWND controller, const Settings& settings, const PlayerRoute* routes, UINT count,
                      bool paused, bool resumeIntegrated, bool limitFps, bool resetGpuCooldown) {
    if (count > kMaxDisplays || (count && !routes)) return false;
    RouteGroup groups[kMaxDisplays]{};
    UINT groupCount = 0;
    for (UINT i = 0; i < count; ++i) {
        const wchar_t* path = routes[i].path;
        if (!path || !*path) continue;
        UINT group = 0;
        while (group < groupCount && !SamePath(groups[group].path, path)) ++group;
        if (group == groupCount) { ++groupCount; groups[group].path = path; }
        groups[group].mask |= 1u << i;
        groups[group].primary |= routes[i].primary;
    }
    if (!count && settings.videoPath[0]) { groups[0] = {settings.videoPath, 0, true}; groupCount = 1; }

    UINT gpuGroup = kMaxDisplays;
    GpuNotice initialNotice = GpuNotice::None;
    if (groupCount && settings.engine == RenderEngine::Integrated) {
        IntegratedAdapter adapter;
        if (SUCCEEDED(adapter.Find())) {
            gpuGroup = PickGpuGroup(groups, groupCount, routes, count,
                                    [&adapter](HMONITOR monitor) { return adapter.Drives(monitor); });
        }
        if (gpuGroup == kMaxDisplays) initialNotice = GpuNotice::NoAdapter;
    } else if (groupCount && settings.engine == RenderEngine::Auto) {
        gpuGroup = PickGpuGroup(groups, groupCount, routes, count,
                                [](HMONITOR monitor) { return MonitorLooksIntegrated(monitor); });
    }

    // The verification counters belong to the process. Keep one hardware decoder so
    // a second stream cannot make a software decode look hardware-accelerated.
    Worker* existing = player;
    UINT match = 0;
    for (; match < groupCount && existing; ++match, existing = existing->next) {
        if (!SameLayout(*existing, routes, count, groups[match].mask) ||
            existing->allowAudio != groups[match].primary ||
            existing->allowGpu != (match == gpuGroup)) break;
    }
    if (match != groupCount || existing) {
        if (!StopPlayer()) return false;
        Worker** link = &player;
        for (UINT group = 0; group < groupCount; ++group) {
            Worker* worker = CreateWorker(controller);
            if (!worker) { StopPlayer(); return false; }
            worker->allowGpu = group == gpuGroup;
            worker->allowAudio = groups[group].primary;
            for (UINT i = 0; i < count; ++i) {
                if (groups[group].mask & (1u << i)) worker->layout[worker->layoutCount++] = routes[i].display;
            }
            *link = worker;
            link = &worker->next;
        }
    }
    bool configured = true;
    UINT group = 0;
    for (Worker* worker = player; worker; worker = worker->next, ++group) {
        const GpuNotice groupNotice = group == 0 ? initialNotice : GpuNotice::None;
        configured &= ChangeSelection(*worker, settings, groups[group].path, paused, resumeIntegrated,
                                      limitFps, groupNotice, resetGpuCooldown);
    }
    if (!configured) StopPlayer();
    return configured;
}

void SetPlayerPolicy(bool paused, bool limitFps) {
    for (Worker* worker = player; worker; worker = worker->next) {
        AcquireSRWLockExclusive(&worker->commandLock);
        const bool changed = worker->paused != paused || worker->limitFps != limitFps;
        worker->paused = paused;
        worker->limitFps = limitFps;
        if (!paused) worker->idleRequested = false;
        ReleaseSRWLockExclusive(&worker->commandLock);
        if (changed) SetEvent(worker->changed);
    }
}

void RequestPlayerDeepIdle() {
    for (Worker* worker = player; worker; worker = worker->next) {
        AcquireSRWLockExclusive(&worker->commandLock);
        worker->idleRequested = worker->paused;
        ReleaseSRWLockExclusive(&worker->commandLock);
        SetEvent(worker->changed);
    }
}

void SetPlayerAudio(bool muted, UINT volume) {
    for (Worker* worker = player; worker; worker = worker->next) {
        if (!worker->allowAudio) continue;
        AcquireSRWLockExclusive(&worker->commandLock);
        worker->settings.muted = muted;
        worker->settings.volume = volume;
        ReleaseSRWLockExclusive(&worker->commandLock);
        SetEvent(worker->changed);
    }
}

void SetPlayerTargets(DesktopTarget* targets, UINT count) {
    for (Worker* worker = player; worker; worker = worker->next) {
        DesktopTarget matched[kMaxDisplays]{};
        UINT used = 0;
        bool allCovered = true;
        for (UINT i = 0; i < count && used < ARRAYSIZE(matched); ++i) {
            if (!RoutesMonitor(*worker, targets[i].monitor)) continue;
            matched[used++] = targets[i];
            allCovered &= targets[i].covered;
        }
        auto* copy = used ? static_cast<DesktopTarget*>(HeapAlloc(GetProcessHeap(), 0, used * sizeof(matched[0]))) : nullptr;
        if (copy) memcpy(copy, matched, used * sizeof(matched[0]));
        AcquireSRWLockExclusive(&worker->commandLock);
        if (worker->targets) HeapFree(GetProcessHeap(), 0, worker->targets);
        worker->targets = copy;
        worker->targetCount = copy ? used : 0;
        worker->covered = copy && allCovered;
        worker->targetsSupplied = true;
        ++worker->targetRevision;
        ReleaseSRWLockExclusive(&worker->commandLock);
        SetEvent(worker->changed);
    }
    if (targets) HeapFree(GetProcessHeap(), 0, targets);
}

PlayerView ReadPlayerView() {
    PlayerView summary{};
    bool anyFailure = false, anyOpening = false, anyWants = false, allIdle = true;
    bool activeIntegrated = false, activeCpu = false, primaryAudio = false;
    PlayerView integratedView{};
    GpuNotice fallbackNotice = GpuNotice::None;
    for (Worker* worker = player; worker; worker = worker->next) {
        InterlockedExchange(&worker->updateQueued, 0);
        const PlayerView view = GroupView(*worker);
        const bool playingFrame = view.state == PlayerState::Playing && view.hasFrame;
        if (playingFrame && view.integrated) {
            if (!activeIntegrated) integratedView = view;
            activeIntegrated = true;
            if (worker->allowAudio) primaryAudio = true;
        } else if (playingFrame && !view.integrated) {
            activeCpu = true;
        }
        if (fallbackNotice == GpuNotice::None && view.gpuNotice != GpuNotice::None) fallbackNotice = view.gpuNotice;
        if (worker == player || (!summary.hasFrame && view.hasFrame) ||
            (summary.state == PlayerState::Idle && view.state != PlayerState::Idle)) summary = view;
        anyWants |= view.wantsGpuTargets;
        anyOpening |= view.state == PlayerState::Opening;
        anyFailure |= view.state == PlayerState::Failed;
        if (view.hasFrame || view.state == PlayerState::Opening) allIdle &= view.deepIdle;
    }
    if (activeIntegrated && !summary.integrated) {
        summary.integrated = true;
        wcscpy_s(summary.adapter, integratedView.adapter);
    }
    if (!summary.hasFrame && anyOpening) summary.state = PlayerState::Opening;
    summary.wantsGpuTargets = anyWants;
    summary.mixedEngines = activeIntegrated && activeCpu;
    summary.audio = primaryAudio;
    summary.gpuNotice = activeIntegrated ? GpuNotice::None : fallbackNotice;
    summary.partialFailure = anyFailure && summary.hasFrame;
    summary.deepIdle = summary.hasFrame && allIdle;
    return summary;
}

bool PlayerHasFrame(HMONITOR monitor) {
    Worker* worker = MonitorWorker(monitor);
    return worker && GroupView(*worker).hasFrame;
}

bool PlayerUsesCpuOn(HMONITOR monitor) {
    Worker* worker = MonitorWorker(monitor);
    if (!worker) return false;
    const auto view = GroupView(*worker);
    return view.hasFrame && !view.integrated;
}

HBITMAP CapturePlayerPreview(const wchar_t* path) {
    if (!path || !*path) return nullptr;
    for (Worker* worker = player; worker; worker = worker->next) {
        if (!SamePath(worker->settings.videoPath, path)) continue;
        AcquireSRWLockShared(&worker->frameLock);
        const HBITMAP bitmap = worker->view.hasFrame && worker->frameGeneration == worker->generation ?
                               worker->frames.CapturePreview() : nullptr;
        ReleaseSRWLockShared(&worker->frameLock);
        return bitmap;
    }
    return nullptr;
}

bool PaintPlayerFrame(HDC dc, const RECT& area, LONG width, LONG height, HMONITOR monitor) {
    Worker* worker = MonitorWorker(monitor);
    if (!worker) return false;
    AcquireSRWLockShared(&worker->frameLock);
    const bool painted = worker->view.hasFrame && worker->frameGeneration == worker->generation &&
                         worker->frames.Paint(dc, area, width, height);
    ReleaseSRWLockShared(&worker->frameLock);
    return painted;
}

bool StopPlayer() {
    Worker* worker = player;
    player = nullptr;
    for (Worker* pending = worker; pending; pending = pending->next) SetEvent(pending->stop);
    const ULONGLONG deadline = GetTickCount64() + 2000;
    bool stopped = true;
    while (worker) {
        Worker* next = worker->next;
        const ULONGLONG now = GetTickCount64();
        stopped &= WaitForSingleObject(worker->thread, now < deadline ? static_cast<DWORD>(deadline - now) : 0) == WAIT_OBJECT_0;
        ReleaseWorker(worker);
        worker = next;
    }
    return stopped;
}
