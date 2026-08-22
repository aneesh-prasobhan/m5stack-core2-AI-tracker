#pragma once

#include <stdint.h>
#include <stddef.h>

// Claude OAuth token maintenance.
//
// Anthropic's login is authorization-code + PKCE and needs a browser, so
// tools/provision.py runs it once on a workstation and pushes the REFRESH
// token here over serial. Access tokens last 8h; Anthropic ROTATES the
// refresh token on every use — persist the replacement immediately or the
// device locks itself out. This credential is its own lineage, so refresh
// here cannot invalidate a Claude Code CLI session on the workstation.

// True once a refresh token is present in NVS.
bool claudeHasCredentials();

// False if the token looks malformed. Triggers an immediate refresh to
// validate it.
bool claudeProvision(const char* refreshToken);

void claudeLogout();

// Ensure a usable access token, refreshing when it is near expiry.
// Returns false when unauthenticated or the refresh failed.
bool claudeEnsureAccessToken(bool force = false);

// Falls back to SECRET_CLAUDE_TOKEN when not yet provisioned.
const char* claudeAccessToken();

// Seconds until the stored access token expires (0 when unknown/expired).
uint32_t claudeTokenTtl();
