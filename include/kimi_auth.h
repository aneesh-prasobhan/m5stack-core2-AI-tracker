#pragma once

#include <stdint.h>
#include <stddef.h>

// Kimi For Coding OAuth (RFC 8628 device authorization grant).
//
// The device runs its own device flow under its own X-Msh-Device-Id, so this
// credential lineage is independent from any kimi-code CLI login.
//
// Kimi ROTATES the refresh token on every refresh (verified against the live
// API). Persist the new one immediately or the device locks itself out
// ~15 minutes later.

struct KimiDeviceCode {
    char     userCode[32];      // shown on screen, typed by the user
    char     deviceCode[160];   // polled against the token endpoint
    char     verifyUri[224];    // verification_uri_complete
    int      interval;          // seconds between polls
    uint32_t expiresAt;         // millis() deadline
    bool     ok;
    char     error[64];
};

enum KimiPollResult {
    KIMI_POLL_PENDING = 0,      // user has not approved yet
    KIMI_POLL_OK      = 1,      // authorized; tokens stored
    KIMI_POLL_SLOWDOWN= 2,      // increase the poll interval
    KIMI_POLL_FAILED  = -1,     // fatal: expired / denied / bad request
};

// True once a refresh token is present in NVS.
bool kimiHasCredentials();

// Stable per-device id (32 hex chars), generated once and kept in NVS.
const char* kimiDeviceId();

void kimiLogout();

// Store a refresh token pushed over serial by tools/provision.py. Kimi does
// not bind refresh tokens to the device id (verified live), so a
// laptop-minted token refreshes cleanly here.
bool kimiProvision(const char* refreshToken);

// Step 1: ask auth.kimi.com for a user code.
bool kimiStartDeviceAuth(KimiDeviceCode& out);

// Step 2: poll until the user approves. Stores access+refresh on success.
KimiPollResult kimiPollDeviceAuth(const KimiDeviceCode& dc, char* errOut, size_t errLen);

// No-op while the access token is still valid, unless force.
bool kimiEnsureAccessToken(bool force = false);

// Current bearer token, or "" when unauthenticated.
const char* kimiAccessToken();

// Adds the X-Msh-* identity headers that the Kimi API expects.
class HTTPClient;
void kimiAddIdentityHeaders(HTTPClient& https);
