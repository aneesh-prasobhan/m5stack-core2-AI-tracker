/*
 * AI Tracker — Claude + Kimi usage monitor for M5Stack Core2
 *
 * Serial provisioning (115200 baud, one command per line):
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

static KimiDeviceCode kimiDC;
static bool           kimiLoginActive = false;
static int            kimiPollIntervalMs = 5000;
static unsigned long  kimiNextPollMs = 0;

// invisible hit zones; uiDrawButtonBar owns the pixels
static Button* btnClaude;
static Button* btnRefresh;
static Button* btnKimi;

// false while no WiFi creds exist; loop() idles on the provisioning screen
static bool online = false;

// yieldToSerial: bail on a pending serial command so stale credentials can be replaced
static bool connectWiFi(bool yieldToSerial = false) {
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
        if (yieldToSerial && Serial.available()) return false;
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
        if (kimiStartDeviceAuth(kimiDC)) {
            kimiLoginActive = true;
            kimiPollIntervalMs = kimiDC.interval * 1000;
            kimiNextPollMs = millis() + kimiPollIntervalMs;
            uiKimiLogin(kimiDC.userCode, kimiDC.verifyUri);
            return;
        }
        memset(&kimiUsage, 0, sizeof(kimiUsage));
        strlcpy(kimiUsage.error, kimiDC.error, sizeof(kimiUsage.error));
    }

    uiDashboard(claudeUsage, kimiUsage, lastFetch,
                WiFi.RSSI(), M5.Axp.GetBatteryLevel(), activeTab);
}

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

// readStringUntil() bails at the Serial timeout mid-line and truncates long
// tokens (Kimi's refresh JWT is ~705 chars), so read bytes until a newline.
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
            continue;
        }
        // >150ms gap after data started: line is done, newline may be lost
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

    // Chunked token transfer: long refresh tokens get cut by the USB-UART
    // link as one line, so BEGIN declares the byte count and CHUNK carries
    // fragments; store only when the received length matches.
    static String s_provBuf;
    static int s_provExpected = -1;   // -1 = idle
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
            // kill any in-flight device login so its poll can't redraw
            // over the freshly provisioned state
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

void setup() {
    M5.begin(true, true, true, true);
    M5.Axp.SetSpkEnable(0);

    Serial.setTimeout(200);

    uiInit();
    uiShowSplash();
    delay(1200);

    uiBootProgress(20, "Connecting WiFi...");
    if (!connectWiFi(true)) {
        const char* s;
        const char* p;
        if (!wifiHasCredentials() && !wifiStaticCredentials(&s, &p)) {
            uiSetupScreen();
        } else {
            // no restart: only loop() reads serial, restarting locked out new credentials
            uiError("WIFI FAILED", "Re-run tools/provision.py --push");
            forceRefresh = false;
        }
        online = false;
    } else {
        online = true;
        uiBootProgress(50, "Syncing time...");
        syncTime();
    }

    // hit zones extend above the drawn boxes for fat fingers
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

void loop() {
    M5.update();

    handleSerialProvisioning();
    pollKimiLogin();

    if (!online) {
        static unsigned long lastRetry = 0;
        if (forceRefresh || millis() - lastRetry > 2000) {
            // new credentials: don't yield, the token commands behind them need the network
            // shortcut: an offline SYNC tap also blocks serial for one attempt, split the flag if it bites
            bool fresh = forceRefresh;
            forceRefresh = false;
            lastRetry = millis();
            if (connectWiFi(!fresh)) {
                online = true;
                syncTime();
                forceRefresh = true;
            }
        }
        delay(20);
        return;
    }

    if (forceRefresh) {
        // answer a waiting serial command first; a blocking HTTPS refresh
        // would starve its reply
        if (!Serial.available()) {
            forceRefresh = false;
            refresh();
            uiUnflashSyncButton(activeTab);
        }
    }

    if (millis() - lastFetch >= (unsigned long)pollMs) {
        refresh();
    }

    static unsigned long lastClock = 0;
    if (millis() - lastClock > 10000) {
        uiDashboardStatus(lastFetch, WiFi.RSSI(), M5.Axp.GetBatteryLevel());
        lastClock = millis();
    }

    delay(20);
}
