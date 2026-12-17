#include "api.h"
#include "config.h"
#include "certs.h"
#include "kimi_auth.h"
#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

static const char* RL_HEADERS[] = {
    "anthropic-ratelimit-unified-5h-utilization",
    "anthropic-ratelimit-unified-5h-reset",
    "anthropic-ratelimit-unified-7d-utilization",
    "anthropic-ratelimit-unified-7d-reset",
};
static const int RL_HEADER_COUNT = 4;

bool fetchClaudeUsage(const char* token, ClaudeUsage& out) {
    WiFiClientSecure client;
    client.setCACert(CA_BUNDLE);

    HTTPClient https;
    if (!https.begin(client, CLAUDE_MESSAGES_ENDPOINT)) {
        strlcpy(out.error, "https_init", sizeof(out.error));
        out.ok = false;
        return false;
    }

    https.addHeader("Authorization", String("Bearer ") + token);
    https.addHeader("anthropic-version", CLAUDE_ANTHROPIC_VERSION);
    https.addHeader("anthropic-beta", "oauth-2025-04-20");
    https.addHeader("content-type", "application/json");
    https.addHeader("User-Agent", "claude-code/2.1.5");
    https.setTimeout(API_TIMEOUT_MS);
    https.collectHeaders(RL_HEADERS, RL_HEADER_COUNT);

    String body = "{\"model\":\"" CLAUDE_PROBE_MODEL "\","
                  "\"max_tokens\":1,"
                  "\"messages\":[{\"role\":\"user\",\"content\":\".\"}]}";

    Serial.printf("[CLAUDE] POST %s\n", CLAUDE_MESSAGES_ENDPOINT);
    int code = https.POST(body);
    Serial.printf("[CLAUDE] HTTP %d\n", code);

    if (code <= 0) {
        snprintf(out.error, sizeof(out.error), "http_%d", code);
        out.ok = false;
        https.end();
        return false;
    }

    String h5u = https.header("anthropic-ratelimit-unified-5h-utilization");
    String h5r = https.header("anthropic-ratelimit-unified-5h-reset");
    String d7u = https.header("anthropic-ratelimit-unified-7d-utilization");
    String d7r = https.header("anthropic-ratelimit-unified-7d-reset");

    Serial.printf("[CLAUDE] 5h: %s  7d: %s\n", h5u.c_str(), d7u.c_str());
    Serial.printf("[CLAUDE] 5h_reset: %s  7d_reset: %s\n", h5r.c_str(), d7r.c_str());

    https.end();

    if (h5u.length() == 0 && d7u.length() == 0) {
        if (code == 401) {
            strlcpy(out.error, "auth_failed", sizeof(out.error));
        } else {
            snprintf(out.error, sizeof(out.error), "no_usage_h_%d", code);
        }
        out.ok = false;
        return false;
    }

    out.h5 = h5u.toFloat() * 100.0f;
    out.d7 = d7u.toFloat() * 100.0f;
    out.h5ResetEpoch = (uint32_t)h5r.toInt();
    out.d7ResetEpoch = (uint32_t)d7r.toInt();
    out.ok = true;
    return true;
}

static uint32_t parseIso8601(const char* s) {
    if (!s || !*s) return 0;
    struct tm t = {};
    // sscanf tolerates the microsecond fraction strptime chokes on
    int y, mo, d, h, mi, se;
    if (sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
    t.tm_hour = h; t.tm_min = mi; t.tm_sec = se;
    return (uint32_t)mktime(&t);   // device clock is UTC via configTime(0,0)
}

// API sends counters as JSON strings ("34"), not numbers
static int toInt(JsonVariant v) {
    if (v.is<const char*>()) return atoi(v.as<const char*>());
    return v.as<int>();
}

static void stripLevelPrefix(const char* in, char* out, size_t len) {
    // "LEVEL_INTERMEDIATE" -> "INTERMEDIATE"
    const char* p = in;
    if (strncmp(p, "LEVEL_", 6) == 0) p += 6;
    strlcpy(out, p, len);
}

bool fetchKimiUsage(KimiUsage& out) {
    memset(&out, 0, sizeof(out));

    if (!kimiHasCredentials()) {
        strlcpy(out.error, "not_authed", sizeof(out.error));
        return false;
    }
    if (!kimiEnsureAccessToken()) {
        strlcpy(out.error, "refresh_failed", sizeof(out.error));
        return false;
    }

    WiFiClientSecure client;
    client.setCACert(CA_BUNDLE);

    HTTPClient https;
    if (!https.begin(client, KIMI_USAGES_ENDPOINT)) {
        strlcpy(out.error, "https_init", sizeof(out.error));
        return false;
    }

    https.addHeader("Authorization", String("Bearer ") + kimiAccessToken());
    kimiAddIdentityHeaders(https);
    https.setTimeout(API_TIMEOUT_MS);

    Serial.printf("[KIMI] GET %s\n", KIMI_USAGES_ENDPOINT);
    int code = https.GET();
    Serial.printf("[KIMI] HTTP %d\n", code);

    if (code == 401) {
        // token rejected despite refresh — force one more round
        https.end();
        if (kimiEnsureAccessToken(true)) {
            if (!https.begin(client, KIMI_USAGES_ENDPOINT)) {
                strlcpy(out.error, "https_init", sizeof(out.error));
                return false;
            }
            https.addHeader("Authorization", String("Bearer ") + kimiAccessToken());
            kimiAddIdentityHeaders(https);
            https.setTimeout(API_TIMEOUT_MS);
            code = https.GET();
            Serial.printf("[KIMI] retry HTTP %d\n", code);
        }
    }

    if (code <= 0) {
        snprintf(out.error, sizeof(out.error), "http_%d", code);
        https.end();
        return false;
    }

    String payload = https.getString();
    https.end();

    if (code != 200) {
        snprintf(out.error, sizeof(out.error), code == 401 ? "auth_failed" : "http_%d", code);
        out.ok = false;
        return false;
    }

    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        strlcpy(out.error, "json_err", sizeof(out.error));
        return false;
    }

    // short rolling window
    JsonObject limit0 = doc["limits"][0];
    if (!limit0.isNull()) {
        JsonObject detail = limit0["detail"];
        JsonObject window = limit0["window"];
        out.h5Limit = toInt(detail["limit"]);
        out.h5Used  = toInt(detail["used"]);
        out.h5ResetEpoch = parseIso8601(detail["resetTime"]);
        if (out.h5Limit > 0) out.h5 = (float)out.h5Used / out.h5Limit * 100.0f;

        int dur = toInt(window["duration"]);
        const char* unit = window["timeUnit"] | "TIME_UNIT_MINUTE";
        out.windowMinutes = dur;
        if (strstr(unit, "HOUR")) out.windowMinutes = dur * 60;
        else if (strstr(unit, "DAY")) out.windowMinutes = dur * 1440;
    }

    // overall subscription window
    JsonObject usage = doc["usage"];
    if (!usage.isNull()) {
        out.totalLimit = toInt(usage["limit"]);
        out.totalUsed  = toInt(usage["used"]);
        out.totalResetEpoch = parseIso8601(usage["resetTime"]);
        if (out.totalLimit > 0) out.total = (float)out.totalUsed / out.totalLimit * 100.0f;
    }

    // membership is absent on some Kimi plans: no tier then, dump user to find the field
    const char* lvl = doc["user"]["membership"]["level"];
    if (lvl && lvl[0]) {
        stripLevelPrefix(lvl, out.tier, sizeof(out.tier));
    } else {
        out.tier[0] = '\0';
        String uj;
        serializeJson(doc["user"], uj);
        Serial.printf("[KIMI] no membership.level; user=%s\n", uj.c_str());
    }

    Serial.printf("[KIMI] 5h=%d/%d total=%d/%d tier=%s\n",
                  out.h5Used, out.h5Limit, out.totalUsed, out.totalLimit, out.tier);
    out.ok = true;
    return true;
}
