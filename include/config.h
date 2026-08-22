#pragma once

// ── Firmware ───────────────────────────────────────────────
#define FW_VERSION              "1.0.0"

// ── Display (M5Stack Core2: 320x240, landscape) ─────────────
// Body splits into two equal cards of CARD_H each.
#define SCREEN_W                320
#define SCREEN_H                240
#define HEADER_H                28
#define FOOTER_H                32
#define BODY_Y                  HEADER_H
#define BODY_H                  (SCREEN_H - HEADER_H - FOOTER_H)
#define CARD_H                  (BODY_H / 2)
// The header title occupies x 8..128. The status readout lives right of
// STATUS_X, so a partial header repaint can never clip the title.
#define STATUS_X                150
// Touch targets extend this far ABOVE the drawn footer boxes. The box is the
// visual affordance; the hit-box is deliberately larger so a fingertip landing
// high still registers.
#define FOOTER_TOUCH_PAD        22
// How long a footer button stays visually "pressed" after a tap (ms).
#define BTN_FLASH_MS            180

// ── Network ─────────────────────────────────────────────────
#define WIFI_CONNECT_TIMEOUT_S  20
#define API_TIMEOUT_MS          15000

// ── Claude (Anthropic) ──────────────────────────────────────
#define CLAUDE_MESSAGES_ENDPOINT "https://api.anthropic.com/v1/messages"
#define CLAUDE_ANTHROPIC_VERSION "2023-06-01"
#define CLAUDE_PROBE_MODEL       "claude-haiku-4-5-20251001"

// OAuth. The client id is the public Claude CLI application id (PKCE public
// client, no client secret exists). The device never runs the browser login
// itself; tools/provision.py does that once and pushes the refresh token.
#define CLAUDE_OAUTH_TOKEN_ENDPOINT "https://api.anthropic.com/v1/oauth/token"
#define CLAUDE_CLIENT_ID            "9d1c250a-e61b-44d9-88ed-5944d1962f5e"
// Access tokens live 8h; refresh an hour early so a poll never races expiry.
#define CLAUDE_TOKEN_REFRESH_LEAD_S 3600

// ── Kimi For Coding ─────────────────────────────────────────
// Endpoints + client id are public constants of the Kimi CLI OAuth app
// (oh-my-pi: packages/ai/src/registry/oauth/kimi.ts). They are NOT secrets:
// the device flow requires explicit user approval in a browser.
#define KIMI_OAUTH_DEVICE_ENDPOINT "https://auth.kimi.com/api/oauth/device_authorization"
#define KIMI_OAUTH_TOKEN_ENDPOINT  "https://auth.kimi.com/api/oauth/token"
#define KIMI_USAGES_ENDPOINT       "https://api.kimi.com/coding/v1/usages"
#define KIMI_CLIENT_ID             "17e5f671-d194-4dfb-9706-5516cb48c098"

// Identity advertised to Kimi. A distinct device id keeps this device's token
// lineage independent from any CLI login on your workstation.
#define KIMI_DEVICE_NAME           "m5stack-core2-ai-tracker"
#define KIMI_DEVICE_MODEL          "M5Stack-Core2"
#define KIMI_OS_VERSION            "ESP32-Arduino"
#define KIMI_CLI_VERSION           "1.0"

// Access tokens live 900s. Refresh early so a poll never races expiry.
#define KIMI_TOKEN_REFRESH_LEAD_S  120

// ── NVS ─────────────────────────────────────────────────────
#define NVS_NAMESPACE           "aitracker"

// ── Polling ─────────────────────────────────────────────────
#define DEFAULT_POLL_SEC        120
#define MIN_POLL_SEC            30
#define MAX_POLL_SEC            300
