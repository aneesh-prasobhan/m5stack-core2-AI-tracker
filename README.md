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
- A Claude subscription (Pro/Max)
- A Kimi For Coding subscription
- Python 3 with `pyserial` (`pip install pyserial`)

## Build and flash

No credentials in the firmware — everything is pushed over serial afterwards.

```bash
git clone https://github.com/YOUR_USERNAME/m5stack-core2-AI-tracker.git
cd m5stack-core2-AI-tracker
pio run -t upload
```

On first boot the device shows a setup screen asking for the provisioning script.

## Provisioning (one-time)

With the device plugged in over USB:

```bash
pip install -r requirements.txt   # one time: pyserial + PySide6
python tools/provision.py
```

A small Qt app opens — it renders correctly and scales automatically on
high-DPI displays. Enter your WiFi, tick the providers you have — skip either
one if you don't use it — pick the serial port, and click
**Connect & Provision**. Browser windows open for the selected logins, then
WiFi credentials and the OAuth refresh tokens are pushed to the device over
serial.

The device stores everything in NVS and renews its own access tokens from then
on. Nothing to re-flash, no tokens in the repo. The device login is independent
and does not affect Claude Code or the Kimi CLI on your computer. Re-run the
same app any time (e.g. after moving WiFi networks); stored logins are reused.

Serial console commands (115200 baud): `STATUS`, `LOGOUT CLAUDE`, `LOGOUT KIMI`.

> An API key (`sk-ant-api03-...`) will **not** work for Claude. Subscription
> usage is only reported for OAuth tokens.

## Kimi login from the device (alternative)

Instead of `--login-kimi` you can tap **KIMI** on an unprovisioned device: it
shows a URL and a short code for the same OAuth device flow.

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
  secrets.h.example   optional compile-time credential fallback
  api.h               data structures
  claude_auth.h       Claude OAuth interface
  kimi_auth.h         Kimi OAuth interface
  wifi_auth.h         WiFi credential store interface
  ui.h                display interface
src/
  main.cpp            setup, loop, buttons, serial provisioning
  api.cpp             HTTP calls
  claude_auth.cpp     Claude token refresh + NVS store
  kimi_auth.cpp       Kimi device flow + token refresh
  wifi_auth.cpp       WiFi credentials in NVS
  ui.cpp              screen drawing
  certs.cpp           TLS root CAs (generated)
tools/
  gen_certs.sh        regenerate certs.cpp
  provision.py        GUI provisioner (logins + WiFi/token push over serial)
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
