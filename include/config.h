#pragma once

#define FW_VERSION              "1.0.0"

// M5Stack Core2: 320x240 landscape. Body splits into two cards of CARD_H.
#define SCREEN_W                320
#define SCREEN_H                240
#define HEADER_H                28
#define FOOTER_H                32
#define BODY_Y                  HEADER_H
#define BODY_H                  (SCREEN_H - HEADER_H - FOOTER_H)
#define CARD_H                  (BODY_H / 2)
// status readout lives right of STATUS_X; partial header repaints start
// there so they never clip the title
#define STATUS_X                150
// hit-box extends this far above the drawn footer box (fat fingers)
#define FOOTER_TOUCH_PAD        22
// visual "pressed" duration after a tap (ms)
#define BTN_FLASH_MS            180

#define WIFI_CONNECT_TIMEOUT_S  20
#define API_TIMEOUT_MS          15000

#define CLAUDE_MESSAGES_ENDPOINT "https://api.anthropic.com/v1/messages"
#define CLAUDE_ANTHROPIC_VERSION "2023-06-01"
#define CLAUDE_PROBE_MODEL       "claude-haiku-4-5-20251001"

// public Claude CLI application id (PKCE public client, no secret exists)
#define CLAUDE_OAUTH_TOKEN_ENDPOINT "https://api.anthropic.com/v1/oauth/token"
#define CLAUDE_CLIENT_ID            "9d1c250a-e61b-44d9-88ed-5944d1962f5e"
// access tokens live 8h
#define CLAUDE_TOKEN_REFRESH_LEAD_S 3600

// public constants of the Kimi CLI OAuth app, NOT secrets
#define KIMI_OAUTH_DEVICE_ENDPOINT "https://auth.kimi.com/api/oauth/device_authorization"
#define KIMI_OAUTH_TOKEN_ENDPOINT  "https://auth.kimi.com/api/oauth/token"
#define KIMI_USAGES_ENDPOINT       "https://api.kimi.com/coding/v1/usages"
#define KIMI_CLIENT_ID             "17e5f671-d194-4dfb-9706-5516cb48c098"

// distinct device identity keeps this token lineage independent from any
// CLI login on a workstation
#define KIMI_DEVICE_NAME           "m5stack-core2-ai-tracker"
#define KIMI_DEVICE_MODEL          "M5Stack-Core2"
#define KIMI_OS_VERSION            "ESP32-Arduino"
#define KIMI_CLI_VERSION           "1.0"

// access tokens live 900s
#define KIMI_TOKEN_REFRESH_LEAD_S  120

#define NVS_NAMESPACE           "aitracker"

#define DEFAULT_POLL_SEC        120
#define MIN_POLL_SEC            30
#define MAX_POLL_SEC            300
