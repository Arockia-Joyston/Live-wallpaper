#pragma once

#include "settings.h"

constexpr UINT kRulesMessage = WM_APP + 5;
constexpr UINT kProcessWatchMessage = WM_APP + 6;

enum class PauseReason { None, Locked, DisplayOff, Remote, ListedApp, Gaming, Covered, BatterySaver, Battery };

struct RuleDecision {
    PauseReason reason = PauseReason::None;
    bool limitFps = false;
    HRGN covered = nullptr;
};

inline bool RegionCoversRect(HRGN region, HRGN monitor, HRGN remainder, const RECT& bounds) {
    return region && SetRectRgn(monitor, bounds.left, bounds.top, bounds.right, bounds.bottom) &&
           CombineRgn(remainder, monitor, region, RGN_DIFF) == NULLREGION;
}

void StartRules(HWND controller, const PowerOptions& options);
void ChangeRules(const PowerOptions& options);
void QueueRules();
void HandleRulePower(WPARAM event, LPARAM data);
void HandleRuleSession(WPARAM event);
RuleDecision EvaluateRules(bool playbackEnabled = true);
void StopRules();
