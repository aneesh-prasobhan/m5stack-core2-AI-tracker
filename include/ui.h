#pragma once

#include <M5Core2.h>
#include "api.h"

enum class ActiveTab { CLAUDE, KIMI };

void uiInit();
void uiShowSplash();
void uiBootProgress(uint8_t pct, const char* msg);
void uiError(const char* line1, const char* line2);
void uiSetupScreen();

void uiDashboard(const ClaudeUsage& claude, const KimiUsage& kimi,
                 unsigned long lastFetchMs, int rssi, uint8_t batPct,
                 ActiveTab activeTab);

// Repaints only the header status zone. Never touches title or body.
void uiDashboardStatus(unsigned long lastFetchMs, int rssi, uint8_t batPct);

void uiDrawButtonBar(ActiveTab activeTab);
void uiFlashSyncButton();
void uiUnflashSyncButton(ActiveTab activeTab);

void uiKimiLogin(const char* userCode, const char* verifyUri);

// Footer touch-zone geometry, shared with main.cpp so hit boxes and painted
// boxes can never drift apart.
#define BTN_W       90
#define BTN_H       (FOOTER_H - 8)
#define BTN_Y       (SCREEN_H - FOOTER_H + 4)
#define BTN_A_X     10
#define BTN_B_X     115
#define BTN_C_X     220

// hit-boxes extend this far above the drawn boxes
#define BTN_TOUCH_Y (BTN_Y - FOOTER_TOUCH_PAD)
#define BTN_TOUCH_H (BTN_H + FOOTER_TOUCH_PAD)
