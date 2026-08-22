#include "kimi_auth.h"
#include "config.h"
#include "certs.h"
#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>

// NVS keys
#define K_REFRESH   "k_refresh"
#define K_ACCESS    "k_access"
#define K_EXPIRES   "k_expires"     // epoch seconds
#define K_DEVICEID  "k_devid"

static String s_access;
static String s_refresh;
static uint32_t s_expiresEpoch = 0;   // epoch seconds; 0 = unknown
static String s_deviceId;
static bool s_loaded = false;

// ── persistence ────────────────────────────────────────────
static void loadFromNvs() {
    if (s_loaded) return;
    s_loaded = true;
    Preferences p;
    p.begin(NVS_NAMESPACE, true);
    s_access  = p.getString(K_ACCESS, "");
    s_refresh = p.getString(K_REFRESH, "");
    s_deviceId = p.getString(K_DEVICEID, "");
    s_expiresEpoch = p.getUInt(K_EXPIRES, 0);
    p.end();
}

static void saveTokens() {
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.putString(K_ACCESS, s_access);
    p.putString(K_REFRESH, s_refresh);
    p.putUInt(K_EXPIRES, s_expiresEpoch);
    p.end();
}

const char* kimiDeviceId() {
    loadFromNvs();
    if (s_deviceId.length() == 0) {
        // 32 hex chars from the eFuse MAC + random, stable across reboots.
        uint8_t mac[6];
        esp_efuse_mac_get_default(mac);
        uint8_t rnd[10];
        esp_fill_random(rnd, sizeof(rnd));
        char buf[33];
        snprintf(buf, sizeof(buf),
                 "%02x%02x%02x%02x%02x%02x"
                 "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 rnd[0], rnd[1], rnd[2], rnd[3], rnd[4],
                 rnd[5], rnd[6], rnd[7], rnd[8], rnd[9]);
        s_deviceId = buf;
        Preferences p;
        p.begin(NVS_NAMESPACE, false);
        p.putString(K_DEVICEID, s_deviceId);
        p.end();
    }
    return s_deviceId.c_str();
}

bool kimiHasCredentials() {
    loadFromNvs();
    return s_refresh.length() > 0;
}

void kimiLogout() {
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.remove(K_ACCESS);
    p.remove(K_REFRESH);
    p.remove(K_EXPIRES);
    p.end();
    s_access = "";
    s_refresh = "";
    s_expiresEpoch = 0;
}

bool kimiProvision(const char* refreshToken) {
    if (!refreshToken || strlen(refreshToken) < 16) return false;
    loadFromNvs();
    s_refresh = refreshToken;
    s_access = "";
    s_expiresEpoch = 0;
    saveTokens();
    return true;
}

// ── HTTP plumbing ──────────────────────────────────────────
static void beginPost(HTTPClient& https, WiFiClientSecure& client,
                      const char* url) {
    client.setCACert(CA_BUNDLE);
    https.begin(client, url);
    https.addHeader("Content-Type", "application/x-www-form-urlencoded");
    https.addHeader("User-Agent", "KimiCLI/" KIMI_CLI_VERSION);
    https.addHeader("X-Msh-Platform", "kimi_cli");
    https.addHeader("X-Msh-Version", KIMI_CLI_VERSION);
    https.addHeader("X-Msh-Device-Id", kimiDeviceId());
    https.addHeader("X-Msh-Device-Name", KIMI_DEVICE_NAME);
    https.addHeader("X-Msh-Device-Model", KIMI_DEVICE_MODEL);
    https.addHeader("X-Msh-Os-Version", KIMI_OS_VERSION);
    https.setTimeout(API_TIMEOUT_MS);
}

// Simple form encoder; values are token-safe (JWTs, codes) so minimal escaping.
static String formBody(std::initializer_list<std::pair<const char*, String>> fields) {
    String body;
    bool first = true;
    for (auto& kv : fields) {
        if (!first) body += '&';
        first = false;
        body += kv.first;
        body += '=';
        // url-encode only the characters that can appear in these values
        String v = kv.second;
        v.replace("%", "%25");
        v.replace("+", "%2B");
        v.replace("&", "%26");
        v.replace("=", "%3D");
        body += v;
    }
    return body;
}

// ── device flow ────────────────────────────────────────────
bool kimiStartDeviceAuth(KimiDeviceCode& out) {
    memset(&out, 0, sizeof(out));

    WiFiClientSecure client;
    HTTPClient https;
    beginPost(https, client, KIMI_OAUTH_DEVICE_ENDPOINT);

    String body = formBody({{"client_id", KIMI_CLIENT_ID}});
    Serial.printf("[KIMI-AUTH] POST device_authorization\n");
    int code = https.POST(body);
    String payload = https.getString();
    https.end();

    if (code != 200) {
        snprintf(out.error, sizeof(out.error), "http_%d", code);
        return false;
    }

    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        strlcpy(out.error, "json_err", sizeof(out.error));
        return false;
    }

    const char* userCode = doc["user_code"];
    const char* deviceCode = doc["device_code"];
    const char* verify = doc["verification_uri_complete"] | doc["verification_uri"];
    int interval = doc["interval"] | 5;
    int expiresIn = doc["expires_in"] | 600;

    if (!userCode || !deviceCode) {
        strlcpy(out.error, "missing_fields", sizeof(out.error));
        return false;
    }

    strlcpy(out.userCode, userCode, sizeof(out.userCode));
    strlcpy(out.deviceCode, deviceCode, sizeof(out.deviceCode));
    strlcpy(out.verifyUri, verify ? verify : "kimi.com/code", sizeof(out.verifyUri));
    out.interval = interval;
    out.expiresAt = millis() + (uint32_t)expiresIn * 1000;
    out.ok = true;
    Serial.printf("[KIMI-AUTH] user_code=%s\n", out.userCode);
    return true;
}

static bool acceptTokenResponse(const String& payload, int code,
                                char* errOut, size_t errLen) {
    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        strlcpy(errOut, "json_err", errLen);
        return false;
    }
    const char* access = doc["access_token"];
    const char* refresh = doc["refresh_token"];
    long expiresIn = doc["expires_in"] | 900;

    if (!access || !refresh) {
        strlcpy(errOut, "missing_tokens", errLen);
        return false;
    }
    s_access = access;
    s_refresh = refresh;
    s_expiresEpoch = (uint32_t)time(nullptr) + (uint32_t)expiresIn;
    saveTokens();
    Serial.printf("[KIMI-AUTH] tokens stored (expires_in=%ld)\n", expiresIn);
    return true;
}

KimiPollResult kimiPollDeviceAuth(const KimiDeviceCode& dc, char* errOut, size_t errLen) {
    WiFiClientSecure client;
    HTTPClient https;
    beginPost(https, client, KIMI_OAUTH_TOKEN_ENDPOINT);

    String body = formBody({
        {"client_id", KIMI_CLIENT_ID},
        {"device_code", dc.deviceCode},
        {"grant_type", "urn:ietf:params:oauth:grant-type:device_code"},
    });

    int code = https.POST(body);
    String payload = https.getString();
    https.end();

    if (code == 200) {
        return acceptTokenResponse(payload, code, errOut, errLen)
               ? KIMI_POLL_OK : KIMI_POLL_FAILED;
    }

    // Error payload — check the code
    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        snprintf(errOut, errLen, "http_%d", code);
        return KIMI_POLL_FAILED;
    }
    const char* err = doc["error"] | "";
    if (strcmp(err, "authorization_pending") == 0) return KIMI_POLL_PENDING;
    if (strcmp(err, "slow_down") == 0) return KIMI_POLL_SLOWDOWN;

    snprintf(errOut, errLen, "%s", err[0] ? err : "flow_failed");
    return KIMI_POLL_FAILED;
}

// ── token refresh ──────────────────────────────────────────
bool kimiEnsureAccessToken(bool force) {
    loadFromNvs();
    if (s_refresh.length() == 0) return false;

    time_t now = time(nullptr);
    if (!force && s_access.length() > 0 &&
        s_expiresEpoch > (uint32_t)now + KIMI_TOKEN_REFRESH_LEAD_S) {
        return true;  // still valid
    }

    WiFiClientSecure client;
    HTTPClient https;
    beginPost(https, client, KIMI_OAUTH_TOKEN_ENDPOINT);

    String body = formBody({
        {"grant_type", "refresh_token"},
        {"refresh_token", s_refresh},
        {"client_id", KIMI_CLIENT_ID},
    });

    Serial.printf("[KIMI-AUTH] refreshing access token\n");
    int code = https.POST(body);
    String payload = https.getString();
    https.end();

    if (code != 200) {
        Serial.printf("[KIMI-AUTH] refresh failed: HTTP %d\n", code);
        // If the refresh token itself is dead, clear so we re-auth.
        if (code == 400 || code == 401) {
            JsonDocument doc;
            deserializeJson(doc, payload);
            const char* err = doc["error"] | "";
            if (strcmp(err, "invalid_grant") == 0) {
                Serial.printf("[KIMI-AUTH] refresh token invalid — logout\n");
                kimiLogout();
            }
        }
        return false;
    }

    char err[64];
    return acceptTokenResponse(payload, code, err, sizeof(err));
}

const char* kimiAccessToken() {
    loadFromNvs();
    return s_access.c_str();
}

void kimiAddIdentityHeaders(HTTPClient& https) {
    https.addHeader("User-Agent", "KimiCLI/" KIMI_CLI_VERSION);
    https.addHeader("X-Msh-Platform", "kimi_cli");
    https.addHeader("X-Msh-Version", KIMI_CLI_VERSION);
    https.addHeader("X-Msh-Device-Id", kimiDeviceId());
}
