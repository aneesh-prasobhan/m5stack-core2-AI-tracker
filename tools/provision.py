#!/usr/bin/env python3
"""
Graphical provisioner for the M5Stack Core2 AI tracker.

    python tools/provision.py

Pushes WiFi creds and both OAuth refresh tokens to the device over serial,
where they live in NVS. Claude access tokens live ~8h and Kimi's 15 min; the
rotating refresh tokens let the device keep itself logged in indefinitely.

PySide6 GUI: Tk is unusable on Linux without fontconfig (10px bitmap font).
"""

import base64
import functools
import hashlib
import http.server
import json
import os
import secrets
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
import webbrowser

print = functools.partial(print, flush=True)  # noqa: A001

# Public OAuth client ids of the CLI apps. Not secrets: both are public
# clients (PKCE / device flow); the security boundary is the browser consent.
CLAUDE_CLIENT_ID = "9d1c250a-e61b-44d9-88ed-5944d1962f5e"
CLAUDE_AUTHORIZE = "https://claude.ai/oauth/authorize"
CLAUDE_TOKEN = "https://api.anthropic.com/v1/oauth/token"
CALLBACK_PORT = 54545
REDIRECT_URI = f"http://localhost:{CALLBACK_PORT}/callback"
SCOPES = ("org:create_api_key user:profile user:inference "
          "user:sessions:claude_code user:mcp_servers user:file_upload")

KIMI_CLIENT_ID = "17e5f671-d194-4dfb-9706-5516cb48c098"
KIMI_DEVICE_AUTH = "https://auth.kimi.ai/api/oauth/device_authorization"
KIMI_TOKEN = "https://auth.kimi.ai/api/oauth/token"
KIMI_UA = "KimiCLI/1.0"

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CREDS_PATH = os.path.join(REPO_ROOT, ".device-creds.json")


def load_creds():
    if not os.path.exists(CREDS_PATH):
        return {}
    try:
        with open(CREDS_PATH) as fh:
            return json.load(fh)
    except (OSError, json.JSONDecodeError):
        return {}


def save_creds(creds):
    with open(CREDS_PATH, "w") as fh:
        json.dump(creds, fh, indent=2)
    try:
        os.chmod(CREDS_PATH, 0o600)
    except OSError:
        pass  # no POSIX modes on Windows


def post_json(url, payload):
    body = json.dumps(payload).encode()
    req = urllib.request.Request(
        url, data=body, method="POST",
        headers={"Content-Type": "application/json",
                 "Accept": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            return resp.status, json.loads(resp.read().decode())
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            return e.code, json.loads(raw.decode())
        except Exception:
            return e.code, {"error": raw.decode("utf-8", "replace")[:400]}
    except urllib.error.URLError as e:
        return 0, {"error": f"network: {e.reason}"}


def kimi_post_form(url, fields, did, retries=4):
    headers = {
        "Content-Type": "application/x-www-form-urlencoded",
        "Accept": "application/json",
        "User-Agent": KIMI_UA,
        "X-Msh-Platform": "kimi_cli",
        "X-Msh-Device-Id": did,
        "X-Msh-Device-Name": "m5stack-core2-ai-tracker",
        "X-Msh-Device-Model": "M5Stack-Core2",
        "X-Msh-Os-Version": sys.platform,
    }
    body = urllib.parse.urlencode(fields).encode()
    for attempt in range(retries):
        req = urllib.request.Request(url, data=body, headers=headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=30) as resp:
                return resp.status, json.loads(resp.read().decode())
        except urllib.error.HTTPError as e:
            raw = e.read()
            try:
                return e.code, json.loads(raw.decode())
            except Exception:
                return e.code, {"error": raw.decode("utf-8", "replace")[:400]}
        except urllib.error.URLError:
            if attempt == retries - 1:
                return 0, {"error": "network"}
            time.sleep(1.5)
    return 0, {"error": "network"}


def pkce_pair():
    verifier = base64.urlsafe_b64encode(os.urandom(32)).decode().rstrip("=")
    digest = hashlib.sha256(verifier.encode()).digest()
    challenge = base64.urlsafe_b64encode(digest).decode().rstrip("=")
    return verifier, challenge


def run_claude_login(log, ask_code, timeout_s=600):
    """Browser PKCE login. Returns the refresh token or None.

    If the automatic localhost callback times out, ask_code() is invoked so
    the user can paste the redirect URL/code manually.
    """
    # fresh PKCE pair + state every run: a reused verifier is rejected with
    # "Invalid request format" (consumed challenges can't be used twice)
    verifier, challenge = pkce_pair()
    # the CLI uses a hex-only state; match it
    state = secrets.token_hex(16)
    creds = load_creds()
    creds["claude_pending"] = {"verifier": verifier, "state": state}
    save_creds(creds)

    # code=true selects the authorization-code flow at claude.ai; omitting it
    # yields "Invalid request format" after Authorize
    qs = urllib.parse.urlencode({
        "code": "true",
        "client_id": CLAUDE_CLIENT_ID,
        "response_type": "code",
        "redirect_uri": REDIRECT_URI,
        "scope": SCOPES,
        "code_challenge": challenge,
        "code_challenge_method": "S256",
        "state": state,
    })
    url = f"{CLAUDE_AUTHORIZE}?{qs}"

    result = {}

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):  # noqa: N802
            parsed = urllib.parse.urlparse(self.path)
            params = urllib.parse.parse_qs(parsed.query)
            result["code"] = (params.get("code") or [None])[0]
            result["state"] = (params.get("state") or [None])[0]
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.end_headers()
            self.wfile.write(b"<h2>Login received.</h2>You can close this tab "
                             b"and return to the provisioner.")

        def log_message(self, *a):
            pass

    # browsers commonly try ::1 first; bind both so the redirect is always
    # caught. IPv6 may be unavailable -> optional.
    import socket

    class V6Server(http.server.HTTPServer):
        address_family = socket.AF_INET6

    servers = []
    try:
        servers.append(V6Server(("::1", CALLBACK_PORT), Handler))
    except OSError:
        pass
    servers.append(http.server.HTTPServer(("127.0.0.1", CALLBACK_PORT), Handler))
    for s in servers:
        s.timeout = 0.5

    log("[claude] opening browser for Claude login...")
    log(f"[claude] URL: {url}")
    webbrowser.open(url)

    deadline = time.time() + timeout_s
    while time.time() < deadline and "code" not in result:
        for s in servers:
            s.handle_request()
    for s in servers:
        s.server_close()

    if "code" not in result:
        log("[claude] callback timed out; paste the redirect URL instead")
        pasted = ask_code()
        if not pasted:
            return None
        try:
            parsed = urllib.parse.urlparse(pasted.strip())
            params = urllib.parse.parse_qs(parsed.query)
            result["code"] = (params.get("code") or [pasted.strip()])[0]
            result["state"] = (params.get("state") or [state])[0]
        except Exception:
            result["code"] = pasted.strip()
            result["state"] = state

    if not result.get("code"):
        log("[claude] no authorization code received")
        return None
    if result.get("state") != state:
        log("[claude] state mismatch, aborting")
        return None

    status, tok = post_json(CLAUDE_TOKEN, {
        "grant_type": "authorization_code",
        "client_id": CLAUDE_CLIENT_ID,
        "code": result["code"],
        "state": result["state"],
        "redirect_uri": REDIRECT_URI,
        "code_verifier": verifier,
    })
    if status != 200 or not tok.get("refresh_token"):
        log(f"[claude] token exchange failed: HTTP {status} "
            f"{json.dumps(tok)[:300]}")
        return None

    creds.pop("claude_pending", None)
    creds["claude"] = {
        "refresh": tok["refresh_token"],
        "access": tok.get("access_token", ""),
        "expires": int(time.time()) + int(tok.get("expires_in", 28800)),
    }
    save_creds(creds)
    log(f"[claude] login ok (access token ttl {tok.get('expires_in')}s)")
    return tok["refresh_token"]


def run_kimi_login(log, show_code, timeout_s=600):
    """Device flow. show_code(user_code, verify_uri) displays the code in the
    UI; returns the refresh token or None."""
    creds = load_creds()
    did = (creds.get("kimi") or {}).get("device_id") or str(uuid.uuid4())

    status, data = kimi_post_form(KIMI_DEVICE_AUTH, {
        "client_id": KIMI_CLIENT_ID,
    }, did)
    if status != 200 or "device_code" not in data:
        log(f"[kimi] device authorization failed: HTTP {status} "
            f"{json.dumps(data)[:300]}")
        return None

    user_code = data.get("user_code", "?")
    verify_uri = data.get("verification_uri_complete") or data.get(
        "verification_uri", "https://www.kimi.ai/code")
    interval = int(data.get("interval", 5))
    expires_in = int(data.get("expires_in", 600))

    log(f"[kimi] approve the login in your browser (code {user_code})")
    show_code(user_code, verify_uri)
    webbrowser.open(verify_uri)

    deadline = time.time() + min(expires_in, timeout_s)
    while time.time() < deadline:
        time.sleep(max(interval, 2))
        status, tok = kimi_post_form(KIMI_TOKEN, {
            "grant_type": "urn:ietf:params:oauth:grant-type:device_code",
            "client_id": KIMI_CLIENT_ID,
            "device_code": data["device_code"],
        }, did)
        if status == 200 and tok.get("refresh_token"):
            creds["kimi"] = {
                "refresh": tok["refresh_token"],
                "access": tok.get("access_token", ""),
                "expires": int(time.time()) + int(tok.get("expires_in", 900)),
                "device_id": did,
            }
            save_creds(creds)
            log("[kimi] login ok")
            return tok["refresh_token"]
        err = tok.get("error", "")
        if err in ("authorization_pending", "slow_down"):
            if err == "slow_down":
                interval += 5
            continue
        if err == "network":
            continue
        log(f"[kimi] device flow failed: HTTP {status} {err}")
        return None

    log("[kimi] timed out waiting for approval")
    return None


def list_serial_ports():
    try:
        from serial.tools import list_ports
    except ImportError:
        return []

    # skip Linux's phantom motherboard UARTs; only real (usually USB) devices
    def real(p):
        return p.vid is not None or not p.device.startswith("/dev/ttyS")

    def score(p):
        text = " ".join(str(x or "") for x in
                        (p.description, p.product, p.manufacturer)).lower()
        s = 0
        # CP210x (some Core2 batches) and CH340/CH9102 (others)
        if (p.vid, p.pid) in ((0x10C4, 0xEA60), (0x1A86, 0x55D4),
                              (0x1A86, 0x7523), (0x1A86, 0x5523)):
            s += 100
        if p.vid == 0x1A86:
            s += 60
        if "cp210" in text:
            s += 50
        if "silicon labs" in text or "silabs" in text:
            s += 40
        if "ch340" in text or "ch9102" in text or "wch" in text:
            s += 50
        if "usb serial" in text or "usb-serial" in text or "quad rs232" in text:
            s += 20
        if "bluetooth" in text:
            s -= 100
        return s

    ports = [p for p in list_ports.comports() if real(p)]
    return sorted(ports, key=lambda p: (score(p), p.device), reverse=True)


def push_to_device(jobs, port, log, baud=115200):
    """Send (command, payload, ok_prefix, timeout_s) jobs over serial.

    Opening the port asserts DTR/RTS, which resets the ESP32, so both lines
    are dropped before open. The device logs to the same UART, so replies are
    matched by prefix out of the interleaved stream. PROVISION jobs get a
    longer timeout: the device validates the token over HTTPS before answering.
    """
    try:
        import serial
    except ImportError:
        log("!! pyserial not installed — run: pip install -r requirements.txt")
        return False

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.3
    ser.dtr = False
    ser.rts = False
    ser.open()
    time.sleep(0.2)
    ser.reset_input_buffer()

    def converse(command, want, timeout=8):
        data = (command + "\n").encode()
        # the ESP32's 256-byte RX FIFO overruns mid-line on one long burst;
        # feed 64-byte chunks with a short gap
        for i in range(0, len(data), 64):
            ser.write(data[i:i + 64])
            ser.flush()
            time.sleep(0.01)
        deadline = time.time() + timeout
        while time.time() < deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", "replace").strip()
            if not line:
                continue
            if any(line.startswith(p) for p in want):
                return line
            # device diagnostics share the UART; surface them
            if line.startswith("["):
                log(f"[device-log] {line}")
        return None

    try:
        log(f"[serial] {port} @ {baud}, pinging device...")
        status = None
        for _ in range(20):
            status = converse("STATUS", ("STATUS ", "ERR "), timeout=1)
            if status:
                break
        if not status:
            log("!! no response to STATUS — device still booting, or another")
            log("   program (pio device monitor) is holding the port open")
            return False
        log(f"[device] {status}")

        for command, payload, ok_prefix, timeout_s in jobs:
            if command.startswith("PROVISION "):
                # long tokens get cut by the CH340 link as one line;
                # declare the length, send short chunks
                prov = command.split()[1]  # CLAUDE or KIMI
                r = converse(f"{prov}_BEGIN {len(payload)}", ("OK BEGIN", "ERR "),
                             timeout=timeout_s)
                if r is None or r.startswith("ERR"):
                    log(f"!! {prov} begin failed: {r}")
                    return False
                ok = True
                for i in range(0, len(payload), 48):
                    frag = payload[i:i + 48]
                    last = i + 48 >= len(payload)
                    want = (ok_prefix, "ERR ") if last else ("OK CHUNK", "ERR ")
                    r = converse(f"{prov}_CHUNK {frag}", want, timeout=timeout_s)
                    if r is None:
                        log(f"!! no response during {prov} chunks")
                        return False
                    if r.startswith("ERR"):
                        log(f"!! device rejected {prov}: {r}")
                        return False
                    if last:
                        log(f"[device] {r}")
                    ok = True
            else:
                reply = converse(f"{command} {payload}", (ok_prefix, "ERR "),
                                 timeout=timeout_s)
                if reply is None:
                    log(f"!! no response to {command}")
                    return False
                if reply.startswith("ERR"):
                    log(f"!! device rejected {command}: {reply}")
                    return False
                log(f"[device] {reply}")

        confirm = converse("STATUS", ("STATUS ",), timeout=5)
        if confirm:
            log(f"[device] {confirm}")

        # provisioning set forceRefresh, so the device validates each token
        # over HTTPS right away; watch the log for the real HTTP result
        log("[serial] watching device logs for 8s (token validation)...")
        drain_deadline = time.time() + 8
        healthy = True
        while time.time() < drain_deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", "replace").strip()
            if line.startswith("["):
                log(f"[device-log] {line}")
                if ("refresh failed" in line or "invalid" in line
                        or "logout" in line):
                    healthy = False
    finally:
        ser.close()
    if not healthy:
        log("!! device rejected a token during validation — see [device-log] above")
        return False
    return True


def main():
    from PySide6.QtCore import QObject, Signal
    from PySide6.QtGui import QFont
    from PySide6.QtWidgets import (
        QApplication, QCheckBox, QComboBox, QFormLayout, QGroupBox,
        QHBoxLayout, QLabel, QLineEdit, QPlainTextEdit, QPushButton,
        QVBoxLayout, QWidget,
    )

    app = QApplication(sys.argv)
    base = QFont()
    base.setPointSize(16)
    app.setFont(base)

    creds = load_creds()

    class Bridge(QObject):
        log = Signal(str)
        code = Signal(str)
        state = Signal(str, str)
        busy = Signal(bool)
        show_paste = Signal(bool)

    bridge = Bridge()

    win = QWidget()
    win.setWindowTitle("AI Tracker Provisioner")
    win.resize(760, 780)
    layout = QVBoxLayout(win)

    title = QLabel("AI Tracker Provisioner")
    tf = QFont()
    tf.setPointSize(22)
    tf.setBold(True)
    title.setFont(tf)
    layout.addWidget(title)

    wifi_box = QGroupBox("WiFi")
    wifi_form = QFormLayout(wifi_box)
    ssid_edit = QLineEdit((creds.get("wifi") or {}).get("ssid", ""))
    pass_edit = QLineEdit((creds.get("wifi") or {}).get("pass", ""))
    pass_edit.setEchoMode(QLineEdit.Password)
    wifi_form.addRow("SSID:", ssid_edit)
    wifi_form.addRow("Password:", pass_edit)
    layout.addWidget(wifi_box)

    prov_box = QGroupBox("Providers (tick the ones you have)")
    prov_layout = QFormLayout(prov_box)
    claude_cb = QCheckBox("Claude")
    claude_cb.setChecked(True)
    kimi_cb = QCheckBox("Kimi")
    kimi_cb.setChecked(True)
    claude_state = QLabel("logged in ✓" if creds.get("claude")
                          else "not logged in")
    kimi_state = QLabel("logged in ✓" if creds.get("kimi")
                        else "not logged in")
    prov_layout.addRow(claude_cb, claude_state)
    prov_layout.addRow(kimi_cb, kimi_state)
    layout.addWidget(prov_box)

    port_box = QGroupBox("Serial port (Core2 auto-detected)")
    port_layout = QHBoxLayout(port_box)
    port_combo = QComboBox()
    port_combo.setEditable(True)
    port_layout.addWidget(port_combo, 1)
    layout.addWidget(port_box)

    code_label = QLabel("")
    cf = QFont()
    cf.setPointSize(18)
    cf.setBold(True)
    code_label.setFont(cf)
    code_label.setStyleSheet("color: #0a7;")
    code_label.setWordWrap(True)
    code_label.hide()
    layout.addWidget(code_label)

    paste_row = QHBoxLayout()
    paste_edit = QLineEdit()
    paste_edit.setPlaceholderText("Paste Claude redirect URL or code")
    paste_btn = QPushButton("OK")
    paste_row.addWidget(paste_edit, 1)
    paste_row.addWidget(paste_btn)
    paste_holder = QWidget()
    paste_holder.setLayout(paste_row)
    paste_holder.hide()
    layout.addWidget(paste_holder)

    log_view = QPlainTextEdit()
    log_view.setReadOnly(True)
    layout.addWidget(log_view, 1)

    run_btn = QPushButton("Connect && Provision")
    rf = QFont()
    rf.setPointSize(18)
    rf.setBold(True)
    run_btn.setFont(rf)
    layout.addWidget(run_btn)

    def is_core2(p):
        text = " ".join(str(x or "") for x in
                        (p.description, p.product, p.manufacturer)).lower()
        return (p.vid in (0x10C4, 0x1A86)
                or "cp210" in text or "silicon labs" in text
                or "ch340" in text or "ch9102" in text or "wch" in text)

    def refresh_ports():
        ports = list_serial_ports()
        current = port_combo.currentData()
        port_combo.blockSignals(True)
        port_combo.clear()
        core2_idx = -1
        for i, p in enumerate(ports):
            port_combo.addItem(f"{p.device} — {p.description}", p.device)
            if core2_idx < 0 and is_core2(p):
                core2_idx = i
        if current:
            idx = port_combo.findData(current)
            if idx >= 0:
                port_combo.setCurrentIndex(idx)
        if core2_idx >= 0:
            port_combo.setCurrentIndex(core2_idx)
        elif port_combo.count() and not current:
            port_combo.setCurrentIndex(0)
        port_combo.blockSignals(False)

    refresh_ports()

    # re-scan so a Core2 plugged in after launch is picked up
    from PySide6.QtCore import QTimer
    port_timer = QTimer(win)
    port_timer.setInterval(1500)
    port_timer.timeout.connect(refresh_ports)
    port_timer.start()

    bridge.log.connect(log_view.appendPlainText)
    bridge.code.connect(
        lambda t: (code_label.setText(t), code_label.setVisible(bool(t))))
    bridge.state.connect(
        lambda name, val: (claude_state if name == "claude"
                           else kimi_state).setText(val))
    bridge.busy.connect(lambda b: run_btn.setEnabled(not b))
    bridge.show_paste.connect(paste_holder.setVisible)

    paste_event = threading.Event()
    paste_holder_value = {}

    def submit_paste():
        paste_holder_value["value"] = paste_edit.text().strip()
        paste_event.set()

    paste_btn.clicked.connect(submit_paste)
    paste_edit.returnPressed.connect(submit_paste)

    def log(msg):
        bridge.log.emit(msg)

    def show_code(user_code, verify_uri):
        bridge.code.emit(f"Kimi: open {verify_uri} — code: {user_code}")

    def ask_code():
        paste_event.clear()
        bridge.show_paste.emit(True)
        paste_event.wait()
        bridge.show_paste.emit(False)
        return paste_holder_value.get("value")

    def worker(ssid, pw, want_claude, want_kimi, port):
        try:
            if not ssid:
                log("!! WiFi SSID is required")
                return
            if len(ssid) > 32 or len(pw) > 64:
                log("!! SSID > 32 chars or password > 64 chars")
                return
            if not want_claude and not want_kimi:
                log("!! tick at least one provider")
                return

            c = load_creds()
            c["wifi"] = {"ssid": ssid, "pass": pw}

            # a stored refresh token may have been rotated away by an earlier
            # device/script use; validate before trusting it
            if want_claude and (c.get("claude") or {}).get("refresh"):
                log("[claude] validating stored login...")
                st, tok = post_json(CLAUDE_TOKEN, {
                    "grant_type": "refresh_token",
                    "client_id": CLAUDE_CLIENT_ID,
                    "refresh_token": c["claude"]["refresh"],
                })
                if st == 200 and tok.get("refresh_token"):
                    # the validation itself rotated the token; keep the new one
                    c["claude"]["refresh"] = tok["refresh_token"]
                    c["claude"]["access"] = tok.get("access_token", "")
                    c["claude"]["expires"] = int(time.time()) + int(
                        tok.get("expires_in", 28800))
                    log("[claude] stored login still valid")
                else:
                    log("[claude] stored login expired/rotated; re-login needed")
                    c.pop("claude", None)

            # Kimi refresh tokens rotate too; validate the stored one before
            # trusting it, and persist the rotated token the check returns.
            if want_kimi and (c.get("kimi") or {}).get("refresh"):
                log("[kimi] validating stored login...")
                did = (c.get("kimi") or {}).get("device_id") or str(uuid.uuid4())
                st, tok = kimi_post_form(KIMI_TOKEN, {
                    "grant_type": "refresh_token",
                    "refresh_token": c["kimi"]["refresh"],
                    "client_id": KIMI_CLIENT_ID,
                }, did)
                if st == 200 and tok.get("refresh_token"):
                    c["kimi"]["refresh"] = tok["refresh_token"]
                    c["kimi"]["access"] = tok.get("access_token", "")
                    c["kimi"]["expires"] = int(time.time()) + int(
                        tok.get("expires_in", 900))
                    c["kimi"]["device_id"] = did
                    log("[kimi] stored login still valid")
                else:
                    log(f"[kimi] stored login expired/rotated; re-login needed "
                        f"(HTTP {st} {tok.get('error', '')})")
                    c.pop("kimi", None)
            save_creds(c)

            if want_claude and not (c.get("claude") or {}).get("refresh"):
                if not run_claude_login(log, ask_code):
                    log("!! Claude login failed; aborting")
                    return
                bridge.state.emit("claude", "logged in ✓")
            if want_kimi and not (c.get("kimi") or {}).get("refresh"):
                if not run_kimi_login(log, show_code):
                    bridge.code.emit("")
                    log("!! Kimi login failed; aborting")
                    return
                bridge.code.emit("")
                bridge.state.emit("kimi", "logged in ✓")

            c = load_creds()
            jobs = [("WIFI", f"{ssid}\t{pw}", "OK WIFI", 8)]
            if want_claude and (c.get("claude") or {}).get("refresh"):
                jobs.append(("PROVISION CLAUDE", c["claude"]["refresh"],
                             "OK CLAUDE", 30))
            if want_kimi and (c.get("kimi") or {}).get("refresh"):
                jobs.append(("PROVISION KIMI", c["kimi"]["refresh"],
                             "OK KIMI", 30))

            if not port:
                log("!! pick a serial port (or plug the device in and hit "
                    "Refresh)")
                return
            if push_to_device(jobs, port, log):
                done = ["WiFi"]
                if want_claude:
                    done.append("Claude")
                if want_kimi:
                    done.append("Kimi")
                log("")
                log("=" * 46)
                bridge.code.emit(f"✓ Success — provisioned: {', '.join(done)}")
                log(f"SUCCESS — provisioned: {', '.join(done)}")
                log("The device now refreshes on its own. You're all set.")
                log("=" * 46)
        except Exception as e:  # keep the GUI alive on any failure
            log(f"!! unexpected error: {e}")
        finally:
            bridge.busy.emit(False)

    def run():
        port = port_combo.currentData() or port_combo.currentText().split(
            " — ")[0].strip()
        bridge.busy.emit(True)
        threading.Thread(
            target=worker,
            args=(ssid_edit.text().strip(), pass_edit.text(),
                  claude_cb.isChecked(), kimi_cb.isChecked(), port),
            daemon=True).start()

    run_btn.clicked.connect(run)
    win.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
