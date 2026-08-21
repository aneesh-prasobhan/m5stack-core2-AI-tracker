# M5Stack Core2 — AI Subscription Tracker

Track Claude and Kimi For Coding subscription usage on an M5Stack Core2.

| Claude | Kimi |
|:------:|:----:|
| ![Claude usage view](pics/claude.jpg) | ![Kimi usage view](pics/Kimi.jpg) |

## What it shows

| View | Content |
|------|---------|
| **CLAUDE** | 5-hour and 7-day rate-limit utilization with reset countdowns |
| **KIMI** | 5-hour rolling window and overall subscription quota, membership tier |

Both views auto-refresh every 2 minutes. Tap **SYNC** to force an update.

## Prerequisites

- M5Stack Core2
- WiFi network
- A Claude OAuth access token
- A Kimi For Coding subscription

## Build and flash

```bash
git clone https://github.com/YOUR_USERNAME/m5stack-core2-AI-tracker.git
cd m5stack-core2-AI-tracker
cp include/secrets.h.example include/secrets.h
```

Edit `include/secrets.h` and set:

- `SECRET_WIFI_SSID` / `SECRET_WIFI_PASS` — your WiFi
- `SECRET_CLAUDE_TOKEN` — see below

```bash
pio run -t upload
```

## Getting your Claude token

The firmware needs an OAuth access token (`sk-ant-oat01-...`). If you use Claude
Code, you already have one — it is stored after `claude login`:

```bash
jq -r .claudeAiOauth.accessToken ~/.claude/.credentials.json
```

Copy that into `include/secrets.h` as `SECRET_CLAUDE_TOKEN`, then `pio run -t upload`.

> An API key (`sk-ant-api03-...`) will **not** work. Subscription usage is only
> reported for OAuth tokens.

> Access tokens last about 8 hours. When the display shows `auth_failed`, re-run
> the command above and re-flash.

## Setting up Kimi

No secrets to paste. The device runs its own OAuth device flow.

1. Flash and boot the device
2. Tap **KIMI**
3. The screen shows a URL and a short code
4. Open the URL in your browser and enter the code
5. The device stores its tokens and starts showing usage

The tokens auto-refresh. The device identity is independent of any CLI tool on your computer.

## Buttons

| Button | Action |
|--------|--------|
| CLAUDE | Show Claude usage |
| SYNC | Refresh now |
| KIMI | Show Kimi usage (or start login) |

## Project layout

```
include/
  config.h            constants, endpoints, layout
  secrets.h.example   template for WiFi + Claude token
  api.h               data structures
  kimi_auth.h         Kimi OAuth interface
  ui.h                display interface
src/
  main.cpp            setup, loop, button logic
  api.cpp             HTTP calls
  kimi_auth.cpp       Kimi device flow + token refresh
  ui.cpp              screen drawing
  certs.cpp           TLS root CAs (generated)
tools/
  gen_certs.sh        regenerate certs.cpp
  kimi_device_login.py  host-side device-flow tester
```

## Regenerating TLS roots

If the API endpoints rotate their CAs:

```bash
./tools/gen_certs.sh
```

This rebuilds `src/certs.cpp` from your system trust store and verifies both endpoints.

## Acknowledgements

- [`m5core2_blukiihub_tester`](../m5core2_blukiihub_tester) — Core2 base patterns
- [`claude-usage-stick`](../claude-usage-stick) — Claude usage logic
- [`oh-my-pi`](https://github.com/can1357/oh-my-pi) — Kimi OAuth endpoints and flow

## License

MIT
