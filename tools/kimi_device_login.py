#!/usr/bin/env python3
"""
Kimi Code device-authorization login + usage probe.

Runs the RFC 8628 device flow under this project's own device identity, so the
resulting refresh token is an INDEPENDENT credential lineage. It will not
rotate, invalidate, or otherwise disturb the kimi-code credential that omp
keeps in ~/.omp/agent/agent.db.

Purpose:
  1. Validate the exact requests the ESP32 firmware will make.
  2. Capture the /coding/v1/usages response schema.
  3. Mint a refresh token to provision onto the device.

Endpoints (from oh-my-pi, packages/ai/src/registry/oauth/kimi.ts):
  POST https://auth.kimi.com/api/oauth/device_authorization
  POST https://auth.kimi.com/api/oauth/token
  GET  https://api.kimi.com/coding/v1/usages

Usage:
  python3 tools/kimi_device_login.py            # full login, then probe usage
  python3 tools/kimi_device_login.py --probe    # refresh + probe using saved creds
"""

import argparse
import functools
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

# stdout is a pipe under the agent harness; unbuffered prints keep the user
# code visible even if the process is interrupted mid-poll.
print = functools.partial(print, flush=True)  # noqa: A001

OAUTH_HOST = "https://auth.kimi.com"
API_BASE = "https://api.kimi.com/coding/v1"
CLIENT_ID = "17e5f671-d194-4dfb-9706-5516cb48c098"

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CREDS_PATH = os.path.join(REPO_ROOT, ".kimi-device-creds.json")

DEVICE_NAME = "m5stack-core2-ai-tracker"
DEVICE_MODEL = "M5Stack-Core2"
OS_VERSION = "ESP32-Arduino"
CLI_VERSION = "1.0"


def load_creds():
    if not os.path.exists(CREDS_PATH):
        return {}
    with open(CREDS_PATH) as fh:
        return json.load(fh)


def save_creds(creds):
    with open(CREDS_PATH, "w") as fh:
        json.dump(creds, fh, indent=2)
    os.chmod(CREDS_PATH, 0o600)
    print(f"[saved] {CREDS_PATH} (mode 600)")


def device_id(creds):
    """Stable per-install device id, independent of omp's."""
    did = creds.get("device_id")
    if not did:
        did = uuid.uuid4().hex
        creds["device_id"] = did
    return did


def common_headers(did):
    return {
        "User-Agent": f"KimiCLI/{CLI_VERSION}",
        "X-Msh-Platform": "kimi_cli",
        "X-Msh-Version": CLI_VERSION,
        "X-Msh-Device-Id": did,
        "X-Msh-Device-Name": DEVICE_NAME,
        "X-Msh-Device-Model": DEVICE_MODEL,
        "X-Msh-Os-Version": OS_VERSION,
    }


def post_form(url, fields, did, retries=4):
    """POST a form. Transient TLS/connection errors are retried with backoff;
    auth.kimi.com resets the connection intermittently while polling."""
    body = urllib.parse.urlencode(fields).encode()
    headers = common_headers(did)
    headers["Content-Type"] = "application/x-www-form-urlencoded"

    last_err = None
    for attempt in range(retries):
        req = urllib.request.Request(url, data=body, headers=headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=20) as resp:
                return resp.status, json.loads(resp.read())
        except urllib.error.HTTPError as e:
            raw = e.read()
            try:
                return e.code, json.loads(raw)
            except Exception:
                return e.code, {"_raw": raw.decode("utf-8", "replace")}
        except (urllib.error.URLError, ConnectionResetError, TimeoutError) as e:
            last_err = e
            backoff = 2 * (attempt + 1)
            print(f"  ~ network error ({e}); retrying in {backoff}s")
            time.sleep(backoff)

    return 0, {"error": "network", "error_description": str(last_err)}


def get_json(url, token, did):
    headers = common_headers(did)
    headers["Authorization"] = f"Bearer {token}"
    req = urllib.request.Request(url, headers=headers, method="GET")
    try:
        with urllib.request.urlopen(req, timeout=20) as resp:
            return resp.status, json.loads(resp.read()), dict(resp.headers)
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            return e.code, json.loads(raw), dict(e.headers)
        except Exception:
            return e.code, {"_raw": raw.decode("utf-8", "replace")}, dict(e.headers)


def start(creds):
    """Request device authorization, persist device_code, print the user code."""
    did = device_id(creds)
    print(f"[device-id] {did}")

    status, payload = post_form(
        f"{OAUTH_HOST}/api/oauth/device_authorization",
        {"client_id": CLIENT_ID},
        did,
    )
    if status != 200:
        print(f"!! device_authorization failed: HTTP {status}")
        print(json.dumps(payload, indent=2)[:1000])
        sys.exit(1)

    user_code = payload.get("user_code")
    device_code = payload.get("device_code")
    verify = payload.get("verification_uri_complete") or payload.get("verification_uri")
    interval = payload.get("interval") or 5
    expires_in = payload.get("expires_in") or 600

    if not user_code or not device_code:
        print("!! response missing user_code/device_code:")
        print(json.dumps(payload, indent=2))
        sys.exit(1)

    creds["device_code"] = device_code
    creds["poll_interval"] = interval
    creds["poll_deadline"] = time.time() + expires_in
    save_creds(creds)

    print()
    print("=" * 58)
    print("  APPROVE THIS DEVICE IN YOUR BROWSER")
    print("=" * 58)
    print(f"  URL:  {verify}")
    print(f"  CODE: {user_code}")
    print("=" * 58)
    print(f"  valid for {expires_in}s — then run:  python3 tools/kimi_device_login.py --poll")
    print()
    return creds


def poll(creds, budget=45):
    """Poll for the token for at most `budget` seconds, then exit cleanly."""
    did = device_id(creds)
    device_code = creds.get("device_code")
    if not device_code:
        print("!! no device_code saved; run --start first")
        sys.exit(1)

    interval = creds.get("poll_interval") or 5
    deadline = min(creds.get("poll_deadline", 0), time.time() + budget)
    wait = max(1, interval)

    while time.time() < deadline:
        time.sleep(wait)
        status, tok = post_form(
            f"{OAUTH_HOST}/api/oauth/token",
            {
                "client_id": CLIENT_ID,
                "device_code": device_code,
                "grant_type": "urn:ietf:params:oauth:grant-type:device_code",
            },
            did,
        )
        if status == 200 and tok.get("access_token"):
            print("[ok] authorized")
            creds.update(
                {
                    "access": tok["access_token"],
                    "refresh": tok.get("refresh_token"),
                    "expires": int(time.time() * 1000) + int(tok.get("expires_in", 900)) * 1000,
                }
            )
            creds.pop("device_code", None)
            save_creds(creds)
            return creds

        err = tok.get("error")
        if err == "authorization_pending":
            print("  ... pending")
            continue
        if err == "slow_down":
            wait += 5
            print(f"  ... slow_down, backing off to {wait}s")
            continue
        if err == "network":
            # Exhausted retries for this poll; the device_code is still valid
            # until the deadline, so keep polling rather than aborting.
            print("  ... network flaky, continuing to poll")
            continue
        print(f"!! device flow failed: HTTP {status} {err}")
        print(json.dumps(tok, indent=2)[:1000])
        sys.exit(1)

    print("~~ not authorized yet — approve in the browser, then re-run with --poll")
    sys.exit(2)


def refresh(creds):
    did = device_id(creds)
    if not creds.get("refresh"):
        print("!! no refresh token saved; run without --probe first")
        sys.exit(1)
    status, tok = post_form(
        f"{OAUTH_HOST}/api/oauth/token",
        {
            "grant_type": "refresh_token",
            "refresh_token": creds["refresh"],
            "client_id": CLIENT_ID,
        },
        did,
    )
    if status != 200 or not tok.get("access_token"):
        print(f"!! refresh failed: HTTP {status}")
        print(json.dumps(tok, indent=2)[:1000])
        sys.exit(1)

    rotated = bool(tok.get("refresh_token")) and tok["refresh_token"] != creds["refresh"]
    print(f"[refresh] ok, expires_in={tok.get('expires_in')}s, refresh_rotated={rotated}")
    creds["access"] = tok["access_token"]
    if tok.get("refresh_token"):
        creds["refresh"] = tok["refresh_token"]
    creds["expires"] = int(time.time() * 1000) + int(tok.get("expires_in", 900)) * 1000
    save_creds(creds)
    return creds


def probe_usage(creds):
    did = device_id(creds)
    url = f"{API_BASE}/usages"
    print(f"\n[GET] {url}")
    status, payload, headers = get_json(url, creds["access"], did)
    print(f"[http] {status}")

    rl = {k: v for k, v in headers.items() if "ratelimit" in k.lower() or "x-msh" in k.lower()}
    if rl:
        print("[rate-limit headers]")
        print(json.dumps(rl, indent=2))

    print("\n=========== /usages RESPONSE ===========")
    print(json.dumps(payload, indent=2))
    print("========================================")
    return status == 200


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--start", action="store_true",
                    help="request device authorization and print the user code")
    ap.add_argument("--poll", action="store_true",
                    help="poll for the token after approving in the browser")
    ap.add_argument("--probe", action="store_true",
                    help="refresh saved creds and probe /usages")
    args = ap.parse_args()

    creds = load_creds()

    if args.start:
        start(creds)
        return
    if args.poll:
        creds = poll(creds)
        probe_usage(creds)
        return
    if args.probe:
        creds = refresh(creds)
        probe_usage(creds)
        return

    ap.print_help()


if __name__ == "__main__":
    main()
