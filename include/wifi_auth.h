#pragma once

#include <stddef.h>

// WiFi credentials provisioned over serial (WIFI <ssid>\t<pass>) are stored in
// NVS and take precedence over the optional compile-time secrets.h values.

bool wifiHasCredentials();
void wifiLoadCredentials(char* ssidOut, size_t ssidLen, char* passOut, size_t passLen);
bool wifiProvision(const char* ssid, const char* pass);
void wifiClearCredentials();
bool wifiStaticCredentials(const char** ssid, const char** pass);
