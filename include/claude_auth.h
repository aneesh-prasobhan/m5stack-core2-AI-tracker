#pragma once

#include <stdint.h>
#include <stddef.h>

// Claude OAuth token maintenance.
//
// The device never runs the browser login itself — Anthropic uses an
// authorization-code + PKCE flow that needs a browser and a localhost
// redirect. Instead `tools/provision.py` performs that login once on a
// workstation and pushes the resulting REFRESH token here over serial.
//
// From then on the device is self-sufficient: access tokens last 8h, and
// exchanging the refresh token yields both a new access token and a new
// refresh token. Anthropic ROTATES the refresh token on every use, so the
// replacement must be persisted immediately or the device locks itself out.
//
// The provisioned credential is a lineage of its own, minted by a separate
// login. Refreshing here therefore cannot invalidate a Claude Code CLI
// session on the workstation.

// True once a refresh token is present in NVS.
bool claudeHasCredentials();

// Store a refresh token obtained from provisioning. Returns false if the
// token looks malformed. Triggers an immediate refresh to validate it.
bool claudeProvision(const char* refreshToken);

// Forget stored credentials.
void claudeLogout();

// Ensure a usable access token, refreshing when it is near expiry.
// Returns false when unauthenticated or the refresh failed.
bool claudeEnsureAccessToken(bool force = false);

// Current bearer token. Falls back to SECRET_CLAUDE_TOKEN when the device has
// not been provisioned, so existing flashed setups keep working.
const char* claudeAccessToken();

// Seconds until the stored access token expires (0 when unknown/expired).
uint32_t claudeTokenTtl();
