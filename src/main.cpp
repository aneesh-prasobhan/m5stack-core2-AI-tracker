/*
 * AI Tracker — Claude + Kimi usage monitor for M5Stack Core2
 *
 * Touch buttons:
 *   BtnA (left)   — Claude view
 *   BtnB (middle) — Force refresh (visual flash feedback)
 *   BtnC (right)  — Kimi view (starts device login if not authed)
 *
 * Claude token: static in include/secrets.h (expires ~8h; re-flash to renew).
 * Kimi: device-authorization flow on first use; tokens persist in NVS and
 *       auto-refresh every ~15 min (rotating refresh token).
 */

#include <M5Core2.h>
#include <WiFi.h>
#include <Preferences.h>
#include "config.h"
#include "secrets.h"
#include "api.h"
#include "ui.h"
#include "kimi_auth.h"

static ClaudeUsage claudeUsage;
static KimiUsage   kimiUsage;
static ActiveTab   activeTab = ActiveTab::CLAUDE;
static unsigned long lastFetch = 0;
static int         pollMs = DEFAULT_POLL_SEC * 1000;
static bool        forceRefresh = true;

// Kimi device-login state machine
static KimiDeviceCode kimiDC;
static bool           kimiLoginActive = false;
static int            kimiPollIntervalMs = 5000;
static unsigned long  kimiNextPollMs = 0;

// Touch buttons — invisible hit zones; uiDrawButtonBar owns the pixels.
static Button* btnClaude;
static Button* btnRefresh;
static Button* btnKimi;

// ── WiFi ───────────────────────────────────────────────────
static bool connectWiFi() {
    WiFi.mode(WIFI_STA);
    WiFi.begin(SECRET_WIFI_SSID, SECRET_WIFI_PASS);
    int ticks = 0;
    while (WiFi.status() != WL_CONNECTED) {
        ticks++;
        delay(500);
        if (ticks > WIFI_CONNECT_TIMEOUT_S * 2) return false;
    }
    return true;
}

static void syncTime() {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    struct tm t;
    getLocalTime(&t, 5000);
}

// ── Fetch + draw ───────────────────────────────────────────
static void refresh() {
    if (WiFi.status() != WL_CONNECTED) {
        connectWiFi();
    }

    fetchClaudeUsage(SECRET_CLAUDE_TOKEN, claudeUsage);

    if (kimiHasCredentials()) {
        fetchKimiUsage(kimiUsage);
    } else {
        memset(&kimiUsage, 0, sizeof(kimiUsage));
        strlcpy(kimiUsage.error, "tap KIMI to login", sizeof(kimiUsage.error));
    }

    lastFetch = millis();
    uiDashboard(claudeUsage, kimiUsage, lastFetch,
                WiFi.RSSI(), M5.Axp.GetBatteryLevel(), activeTab);
}

// ── Button callbacks ───────────────────────────────────────
static void onClaudePress(Event& e) {
    activeTab = ActiveTab::CLAUDE;
    kimiLoginActive = false;
    uiDashboard(claudeUsage, kimiUsage, lastFetch,
                WiFi.RSSI(), M5.Axp.GetBatteryLevel(), activeTab);
}

static void onRefreshPress(Event& e) {
    uiFlashSyncButton();
    forceRefresh = true;
}

static void onKimiPress(Event& e) {
    activeTab = ActiveTab::KIMI;

    if (!kimiHasCredentials()) {
        // Start the device-authorization flow
        if (kimiStartDeviceAuth(kimiDC)) {
            kimiLoginActive = true;
            kimiPollIntervalMs = kimiDC.interval * 1000;
            kimiNextPollMs = millis() + kimiPollIntervalMs;
            uiKimiLogin(kimiDC.userCode, kimiDC.verifyUri);
            return;
        }
        // Failed to start — show error
        memset(&kimiUsage, 0, sizeof(kimiUsage));
        strlcpy(kimiUsage.error, kimiDC.error, sizeof(kimiUsage.error));
    }

    uiDashboard(claudeUsage, kimiUsage, lastFetch,
                WiFi.RSSI(), M5.Axp.GetBatteryLevel(), activeTab);
}

// ── Kimi device-login polling (non-blocking, in loop) ─────
static void pollKimiLogin() {
    if (!kimiLoginActive || millis() < kimiNextPollMs) return;
    kimiNextPollMs = millis() + kimiPollIntervalMs;

    char err[64] = {};
    switch (kimiPollDeviceAuth(kimiDC, err, sizeof(err))) {
        case KIMI_POLL_OK:
            kimiLoginActive = false;
            refresh();
            return;
        case KIMI_POLL_PENDING:
            return;
        case KIMI_POLL_SLOWDOWN:
            kimiPollIntervalMs += 5000;
            return;
        case KIMI_POLL_FAILED:
        default:
            kimiLoginActive = false;
            memset(&kimiUsage, 0, sizeof(kimiUsage));
            strlcpy(kimiUsage.error, err[0] ? err : "login_failed", sizeof(kimiUsage.error));
            uiDashboard(claudeUsage, kimiUsage, lastFetch,
                        WiFi.RSSI(), M5.Axp.GetBatteryLevel(), activeTab);
            return;
    }
}

// ── Setup ──────────────────────────────────────────────────
void setup() {
    M5.begin(true, true, true, true);
    M5.Axp.SetSpkEnable(0);  // mute speaker

    uiInit();
    uiShowSplash();
    delay(1200);

    uiBootProgress(20, "Connecting WiFi...");
    if (!connectWiFi()) {
        uiError("WIFI FAILED", "Check credentials in secrets.h");
        delay(5000);
        ESP.restart();
    }

    uiBootProgress(50, "Syncing time...");
    syncTime();

    // Invisible touch zones — extend above the drawn boxes for fat fingers.
    btnClaude  = new Button(BTN_A_X, BTN_TOUCH_Y, BTN_W, BTN_TOUCH_H, false, "");
    btnRefresh = new Button(BTN_B_X, BTN_TOUCH_Y, BTN_W, BTN_TOUCH_H, false, "");
    btnKimi    = new Button(BTN_C_X, BTN_TOUCH_Y, BTN_W, BTN_TOUCH_H, false, "");

    btnClaude->addHandler(onClaudePress,  E_TOUCH);
    btnRefresh->addHandler(onRefreshPress, E_TOUCH);
    btnKimi->addHandler(onKimiPress,     E_TOUCH);

    uiBootProgress(80, "Fetching usage...");
    refresh();
}

// ── Loop ───────────────────────────────────────────────────
void loop() {
    M5.update();

    pollKimiLogin();

    if (forceRefresh) {
        forceRefresh = false;
        refresh();
        // Clear the SYNC flash after refresh
        uiUnflashSyncButton(activeTab);
    }

    if (millis() - lastFetch >= (unsigned long)pollMs) {
        refresh();
    }

    // Refresh the header status readout only.
    static unsigned long lastClock = 0;
    if (millis() - lastClock > 10000) {
        uiDashboardStatus(lastFetch, WiFi.RSSI(), M5.Axp.GetBatteryLevel());
        lastClock = millis();
    }

    delay(20);
}
