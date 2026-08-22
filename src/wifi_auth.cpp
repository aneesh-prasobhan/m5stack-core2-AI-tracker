#include "wifi_auth.h"

#include <Preferences.h>
#include <string.h>

#include "config.h"
#if __has_include("secrets.h")
#include "secrets.h"
#endif

#define NVS_NS       "aitracker"
#define NVS_KEY_SSID "w_ssid"
#define NVS_KEY_PASS "w_pass"

bool wifiHasCredentials() {
    Preferences nvs;
    if (!nvs.begin(NVS_NS, true)) return false;
    bool has = nvs.isKey(NVS_KEY_SSID) && nvs.getString(NVS_KEY_SSID, "").length() > 0;
    nvs.end();
    return has;
}

void wifiLoadCredentials(char* ssidOut, size_t ssidLen, char* passOut, size_t passLen) {
    Preferences nvs;
    nvs.begin(NVS_NS, true);
    String s = nvs.getString(NVS_KEY_SSID, "");
    String p = nvs.getString(NVS_KEY_PASS, "");
    nvs.end();
    strlcpy(ssidOut, s.c_str(), ssidLen);
    strlcpy(passOut, p.c_str(), passLen);
}

bool wifiProvision(const char* ssid, const char* pass) {
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || (pass && strlen(pass) > 64)) return false;
    Preferences nvs;
    if (!nvs.begin(NVS_NS, false)) return false;
    nvs.putString(NVS_KEY_SSID, ssid);
    nvs.putString(NVS_KEY_PASS, pass ? pass : "");
    nvs.end();
    return true;
}

void wifiClearCredentials() {
    Preferences nvs;
    if (!nvs.begin(NVS_NS, false)) return;
    nvs.remove(NVS_KEY_SSID);
    nvs.remove(NVS_KEY_PASS);
    nvs.end();
}

bool wifiStaticCredentials(const char** ssid, const char** pass) {
#ifdef SECRET_WIFI_SSID
    if (SECRET_WIFI_SSID[0]) {
        *ssid = SECRET_WIFI_SSID;
        *pass = SECRET_WIFI_PASS;
        return true;
    }
#endif
    *ssid = nullptr;
    *pass = nullptr;
    return false;
}
