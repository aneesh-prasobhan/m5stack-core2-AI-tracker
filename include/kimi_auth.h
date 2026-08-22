#pragma once

#include <stdint.h>
#include <stddef.h>

// Kimi For Coding OAuth (RFC 8628 device authorization grant).
//
// The device runs its own device flow under its own X-Msh-Device-Id, so it
// holds an INDEPENDENT credential lineage: refreshing here can never
// invalidate the kimi-code login that the omp CLI keeps on your workstation.
//
// Kimi ROTATES the refresh token on every refresh (verified against the live
// API). The new one must therefore be persisted immediately, or the device
// locks itself out ~15 minutes later. kimiRefresh() does that write.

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

// Wipe stored credentials (used by the on-screen "forget" path).
void kimiLogout();

// Store a refresh token pushed in over serial by tools/provision.py, clearing
// any stale access token so the next fetch mints a fresh one under this
// device's own identity. Kimi does not bind refresh tokens to the device id
// (verified live), so a laptop-minted token refreshes cleanly here.
bool kimiProvision(const char* refreshToken);

// Step 1: ask auth.kimi.com for a user code.
bool kimiStartDeviceAuth(KimiDeviceCode& out);

// Step 2: poll until the user approves. Stores access+refresh on success.
KimiPollResult kimiPollDeviceAuth(const KimiDeviceCode& dc, char* errOut, size_t errLen);

// Exchange the stored refresh token for a fresh access token, persisting the
// rotated refresh token. Safe to call often; no-ops while the access token is
// still valid unless `force` is set.
bool kimiEnsureAccessToken(bool force = false);

// Current bearer token, or "" when unauthenticated.
const char* kimiAccessToken();

// Adds the X-Msh-* identity headers that the Kimi API expects.
class HTTPClient;
void kimiAddIdentityHeaders(HTTPClient& https);
