#include "claude_auth.h"
#include "config.h"
#include "certs.h"
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>

// NVS keys (kept short; NVS caps key names at 15 chars)
#define C_REFRESH   "c_refresh"
#define C_ACCESS    "c_access"
#define C_EXPIRES   "c_expires"      // epoch seconds

static String   s_access;
static String   s_refresh;
static uint32_t s_expiresEpoch = 0;
static bool     s_loaded = false;

static void loadFromNvs() {
    if (s_loaded) return;
    s_loaded = true;
    Preferences p;
    p.begin(NVS_NAMESPACE, true);
    s_access  = p.getString(C_ACCESS, "");
    s_refresh = p.getString(C_REFRESH, "");
    s_expiresEpoch = p.getUInt(C_EXPIRES, 0);
    p.end();
}

static void saveTokens() {
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.putString(C_ACCESS, s_access);
    p.putString(C_REFRESH, s_refresh);
    p.putUInt(C_EXPIRES, s_expiresEpoch);
    p.end();
}

bool claudeHasCredentials() {
    loadFromNvs();
    return s_refresh.length() > 0;
}

void claudeLogout() {
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.remove(C_ACCESS);
    p.remove(C_REFRESH);
    p.remove(C_EXPIRES);
    p.end();
    s_access = "";
    s_refresh = "";
    s_expiresEpoch = 0;
}

// Anthropic's token endpoint speaks JSON, unlike Kimi's form-encoded one.
static bool postToken(const String& body, String& payloadOut, int& codeOut) {
    WiFiClientSecure client;
    client.setCACert(CA_BUNDLE);

    HTTPClient https;
    if (!https.begin(client, CLAUDE_OAUTH_TOKEN_ENDPOINT)) {
        codeOut = -1;
        return false;
    }
    https.addHeader("Content-Type", "application/json");
    https.addHeader("anthropic-beta", "oauth-2025-04-20");
    https.addHeader("User-Agent", "claude-code/2.1.5");
    https.setTimeout(API_TIMEOUT_MS);

    codeOut = https.POST(body);
    payloadOut = https.getString();
    https.end();
    return codeOut > 0;
}

static bool acceptTokenResponse(const String& payload) {
    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        Serial.println("[CLAUDE-AUTH] json_err");
        return false;
    }
    const char* access  = doc["access_token"];
    const char* refresh = doc["refresh_token"];
    long expiresIn = doc["expires_in"] | 28800;

    if (!access) {
        Serial.println("[CLAUDE-AUTH] missing access_token");
        return false;
    }
    s_access = access;
    // Anthropic rotates the refresh token; persist the new one immediately.
    // If the response omits it, the existing one stays valid.
    if (refresh && refresh[0]) s_refresh = refresh;
    s_expiresEpoch = (uint32_t)time(nullptr) + (uint32_t)expiresIn;
    saveTokens();
    Serial.printf("[CLAUDE-AUTH] tokens stored (expires_in=%ld, rotated=%d)\n",
                  expiresIn, refresh ? 1 : 0);
    return true;
}

bool claudeProvision(const char* refreshToken) {
    if (!refreshToken || strlen(refreshToken) < 20) return false;

    loadFromNvs();
    s_refresh = refreshToken;
    s_access = "";
    s_expiresEpoch = 0;
    saveTokens();
    Serial.printf("[CLAUDE-AUTH] provisioned refresh token (%d chars)\n",
                  (int)strlen(refreshToken));

    // Validate immediately so provisioning fails loudly rather than at the
    // next poll.
    return claudeEnsureAccessToken(true);
}

bool claudeEnsureAccessToken(bool force) {
    loadFromNvs();
    if (s_refresh.length() == 0) return false;

    time_t now = time(nullptr);
    if (!force && s_access.length() > 0 &&
        s_expiresEpoch > (uint32_t)now + CLAUDE_TOKEN_REFRESH_LEAD_S) {
        return true;
    }

    JsonDocument req;
    req["grant_type"] = "refresh_token";
    req["client_id"] = CLAUDE_CLIENT_ID;
    req["refresh_token"] = s_refresh;
    String body;
    serializeJson(req, body);

    Serial.println("[CLAUDE-AUTH] refreshing access token");
    String payload;
    int code = 0;
    if (!postToken(body, payload, code)) {
        Serial.printf("[CLAUDE-AUTH] refresh transport error %d\n", code);
        return false;
    }

    if (code != 200) {
        Serial.printf("[CLAUDE-AUTH] refresh failed: HTTP %d\n", code);
        // A dead refresh token can never recover; clear it so the UI can say
        // "needs provisioning" instead of retrying forever.
        if (code == 400 || code == 401) {
            JsonDocument doc;
            deserializeJson(doc, payload);
            const char* err = doc["error"] | "";
            if (strcmp(err, "invalid_grant") == 0) {
                Serial.println("[CLAUDE-AUTH] refresh token invalid — logout");
                claudeLogout();
            }
        }
        return false;
    }

    return acceptTokenResponse(payload);
}

const char* claudeAccessToken() {
    loadFromNvs();
    if (s_access.length() > 0) return s_access.c_str();
#ifdef SECRET_CLAUDE_TOKEN
    // Back-compat: devices flashed with a token in secrets.h keep working
    // until they are provisioned.
    return SECRET_CLAUDE_TOKEN;
#else
    return "";
#endif
}

uint32_t claudeTokenTtl() {
    loadFromNvs();
    time_t now = time(nullptr);
    if (s_expiresEpoch <= (uint32_t)now) return 0;
    return s_expiresEpoch - (uint32_t)now;
}
