/*
 * AI Tracker — Claude + Kimi usage monitor for M5Stack Core2
 *
 * Touch buttons:
 *   BtnA (left)   — Claude view
 *   BtnB (middle) — Force refresh (visual flash feedback)
 *   BtnC (right)  — Kimi view (starts device login if not authed)
 *
 * WiFi: SSID/password provisioned over serial into NVS; the optional
 *       compile-time SECRET_WIFI_SSID/PASS in secrets.h act as fallback.
 * Claude: provisioned once over serial by tools/provision.py; the refresh
 *         token lives in NVS and is exchanged ahead of the 8h expiry.
 * Kimi: provisioned over serial or via on-device authorization flow; tokens
 *       persist in NVS and auto-refresh (rotating refresh token).
 *
 * Serial provisioning protocol (115200 baud, one command per line):
 *   WIFI <ssid>\t<pass>              -> OK WIFI | ERR wifi_rejected
 *   PROVISION CLAUDE <refresh_token> -> OK CLAUDE <ttl_sec> | ERR <reason>
 *   PROVISION KIMI <refresh_token>   -> OK KIMI | ERR <reason>
 *   STATUS -> STATUS wifi=<0|1> claude=<0|1> kimi=<0|1>
 *   LOGOUT CLAUDE|KIMI               -> OK LOGOUT <provider>
 */

#include <M5Core2.h>
#include <WiFi.h>
#include <Preferences.h>
#include "config.h"
#include "api.h"
#include "ui.h"
#include "kimi_auth.h"
#include "claude_auth.h"
#include "wifi_auth.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif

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

// False while no WiFi credentials exist anywhere; loop() idles in the
// provisioning screen instead of reboot-looping.
static bool online = false;

// ── WiFi ───────────────────────────────────────────────────
static bool connectWiFi() {
    char ssid[33] = {};
    char pass[65] = {};
    const char* s = nullptr;
    const char* p = nullptr;
    if (wifiHasCredentials()) {
        wifiLoadCredentials(ssid, sizeof(ssid), pass, sizeof(pass));
        s = ssid;
        p = pass;
    } else if (!wifiStaticCredentials(&s, &p)) {
        return false;
    }
    WiFi.mode(WIFI_STA);
    WiFi.begin(s, p);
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

    claudeEnsureAccessToken();
    fetchClaudeUsage(claudeAccessToken(), claudeUsage);

    if (claudeUsage.error[0] && !claudeHasCredentials() &&
        strstr(claudeUsage.error, "auth") != nullptr) {
        strlcpy(claudeUsage.error, "run tools/provision.py", sizeof(claudeUsage.error));
    }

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

// ── Serial provisioning ────────────────────────────────────
// Read one full line, tolerating the inter-byte gaps that occur while the
// USB-UART streams a long payload. readStringUntil() alone bails after the
// Serial timeout mid-line, truncating long tokens (e.g. Kimi's ~705-char
// refresh JWT), so we loop on bytes until a real newline.
static String readSerialLine() {
    String line;
    line.reserve(1024);
    unsigned long lastByte = millis();
    unsigned long start = lastByte;
    while (true) {
        if (Serial.available()) {
            char c = (char)Serial.read();
            lastByte = millis();
            if (c == '\n') return line;
            if (c != '\r') line += c;
            continue;  // drain the RX FIFO back-to-back; no delay while data flows
        }
        // Only idle when the buffer is momentarily empty. A >150ms gap after
        // data started means the line is done; the newline may have been lost.
        if (line.length() > 0 && millis() - lastByte > 150) return line;
        if (millis() - start > 5000 || line.length() > 2047) return line;
        delayMicroseconds(200);
    }
}

static void handleSerialProvisioning() {
    if (!Serial.available()) return;

    String line = readSerialLine();
    line.trim();
    if (line.isEmpty()) return;

    if (line == "STATUS") {
        const char* s;
        const char* p;
        bool staticWifi = wifiStaticCredentials(&s, &p);
        Serial.printf("STATUS wifi=%d claude=%d kimi=%d\n",
                      (wifiHasCredentials() || staticWifi) ? 1 : 0,
                      claudeHasCredentials() ? 1 : 0,
                      kimiHasCredentials() ? 1 : 0);
        return;
    }

    static const char kWifi[] = "WIFI ";
    if (line.startsWith(kWifi)) {
        String body = line.substring(sizeof(kWifi) - 1);
        int tab = body.indexOf('\t');
        if (tab < 0) tab = body.indexOf('|');
        if (tab < 0) {
            Serial.println("ERR wifi_format");
            return;
        }
        String ssid = body.substring(0, tab);
        String pass = body.substring(tab + 1);
        ssid.trim();
        if (wifiProvision(ssid.c_str(), pass.c_str())) {
            Serial.println("OK WIFI");
            forceRefresh = true;
        } else {
            Serial.println("ERR wifi_rejected");
        }
        return;
    }

    static const char kProvClaude[] = "PROVISION CLAUDE ";
    if (line.startsWith(kProvClaude)) {
        String token = line.substring(sizeof(kProvClaude) - 1);
        token.trim();
        if (claudeProvision(token.c_str())) {
            Serial.printf("OK CLAUDE %u\n", (unsigned)claudeTokenTtl());
            forceRefresh = true;
        } else {
            Serial.println("ERR claude_provision_failed");
        }
        return;
    }

    // Chunked token transfer: a long refresh token is split into short lines
    // that survive the USB-UART link intact. CLAUDE_BEGIN/KIMI_BEGIN declare
    // the exact byte count; CLAUDE_CHUNK/KIMI_CHUNK carry fragments; the token
    // is only stored once the received length matches the declared one.
    static String s_provBuf;
    static int s_provExpected = -1;   // -1 = idle, else bytes still needed
    static bool s_provIsClaude = false;

    static const char kClaudeBegin[] = "CLAUDE_BEGIN ";
    static const char kKimiBegin[] = "KIMI_BEGIN ";
    if (line.startsWith(kClaudeBegin) || line.startsWith(kKimiBegin)) {
        s_provIsClaude = line.startsWith(kClaudeBegin);
        int sp = line.lastIndexOf(' ');
        s_provExpected = line.substring(sp + 1).toInt();
        s_provBuf = "";
        s_provBuf.reserve(s_provExpected + 8);
        Serial.printf("OK BEGIN %d\n", s_provExpected);
        return;
    }

    static const char kClaudeChunk[] = "CLAUDE_CHUNK ";
    static const char kKimiChunk[] = "KIMI_CHUNK ";
    if (line.startsWith(kClaudeChunk) || line.startsWith(kKimiChunk)) {
        if (s_provExpected < 0) {
            Serial.println("ERR no_begin");
            return;
        }
        int sp = line.lastIndexOf(' ');
        s_provBuf += line.substring(sp + 1);
        if ((int)s_provBuf.length() < s_provExpected) {
            Serial.printf("OK CHUNK %d\n", (int)s_provBuf.length());
            return;
        }
        int got = s_provBuf.length();
        int want = s_provExpected;
        s_provExpected = -1;
        if (got != want) {
            Serial.printf("ERR length got=%d want=%d\n", got, want);
            s_provBuf = "";
            return;
        }
        bool ok = s_provIsClaude ? claudeProvision(s_provBuf.c_str())
                                 : kimiProvision(s_provBuf.c_str());
        s_provBuf = "";
        if (!ok) {
            Serial.println(s_provIsClaude ? "ERR claude_provision_failed"
                                          : "ERR kimi_provision_failed");
            return;
        }
        if (s_provIsClaude) {
            Serial.printf("OK CLAUDE %u\n", (unsigned)claudeTokenTtl());
        } else {
            Serial.println("OK KIMI");
            kimiLoginActive = false;
            activeTab = ActiveTab::KIMI;
        }
        forceRefresh = true;
        return;
    }

    static const char kProvKimi[] = "PROVISION KIMI ";
    if (line.startsWith(kProvKimi)) {
        String token = line.substring(sizeof(kProvKimi) - 1);
        token.trim();
        if (kimiProvision(token.c_str())) {
            Serial.println("OK KIMI");
            // Kill any in-flight device login so its poll can't redraw the
            // login screen or an error over the freshly provisioned state.
            kimiLoginActive = false;
            activeTab = ActiveTab::KIMI;
            forceRefresh = true;
        } else {
            Serial.println("ERR kimi_provision_failed");
        }
        return;
    }

    if (line == "LOGOUT CLAUDE") {
        claudeLogout();
        Serial.println("OK LOGOUT CLAUDE");
        return;
    }

    if (line == "LOGOUT KIMI") {
        kimiLogout();
        Serial.println("OK LOGOUT KIMI");
        return;
    }

    Serial.println("ERR unknown_command");
}

// ── Setup ──────────────────────────────────────────────────
void setup() {
    M5.begin(true, true, true, true);
    M5.Axp.SetSpkEnable(0);  // mute speaker

    Serial.setTimeout(200);

    uiInit();
    uiShowSplash();
    delay(1200);

    uiBootProgress(20, "Connecting WiFi...");
    if (!connectWiFi()) {
        const char* s;
        const char* p;
        if (!wifiHasCredentials() && !wifiStaticCredentials(&s, &p)) {
            uiSetupScreen();
            online = false;
        } else {
            uiError("WIFI FAILED", "Re-run tools/provision.py --push");
            delay(5000);
            ESP.restart();
        }
    } else {
        online = true;
        uiBootProgress(50, "Syncing time...");
        syncTime();
    }

    // Invisible touch zones — extend above the drawn boxes for fat fingers.
    btnClaude  = new Button(BTN_A_X, BTN_TOUCH_Y, BTN_W, BTN_TOUCH_H, false, "");
    btnRefresh = new Button(BTN_B_X, BTN_TOUCH_Y, BTN_W, BTN_TOUCH_H, false, "");
    btnKimi    = new Button(BTN_C_X, BTN_TOUCH_Y, BTN_W, BTN_TOUCH_H, false, "");

    btnClaude->addHandler(onClaudePress,  E_TOUCH);
    btnRefresh->addHandler(onRefreshPress, E_TOUCH);
    btnKimi->addHandler(onKimiPress,     E_TOUCH);

    if (online) {
        uiBootProgress(80, "Fetching usage...");
        refresh();
    }
}

// ── Loop ───────────────────────────────────────────────────
void loop() {
    M5.update();

    handleSerialProvisioning();
    pollKimiLogin();

    if (!online) {
        // No WiFi credentials yet: wait for serial provisioning, then retry.
        static unsigned long lastRetry = 0;
        if (forceRefresh || millis() - lastRetry > 2000) {
            forceRefresh = false;
            lastRetry = millis();
            if (connectWiFi()) {
                online = true;
                syncTime();
                forceRefresh = true;
            }
        }
        delay(20);
        return;
    }

    if (forceRefresh) {
        // Don't let a serial line that's waiting for its reply starve behind
        // a blocking HTTPS refresh — answer the command first, refresh after.
        if (!Serial.available()) {
            forceRefresh = false;
            refresh();
            // Clear the SYNC flash after refresh
            uiUnflashSyncButton(activeTab);
        }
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
