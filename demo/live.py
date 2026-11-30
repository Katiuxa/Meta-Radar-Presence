"""META RADAR PRESENCE on this PC: real Wi-Fi neighbors, Bluetooth only when asked.

Run: py -3.11 live.py
Then open http://127.0.0.1:8765/
"""

import csv
import base64
import ctypes
import hashlib
import hmac
import io
import ipaddress
import json
import os
import random
import re
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent
HERE = ROOT
SEEN = HERE / "seen.txt"
DIARY = HERE / "diary.json"
PUSH = HERE / "push.json"
REMOTE = HERE / "remote.json"
VENDOR = HERE / "vendor"
NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
LAST = HERE / "last.txt"
NETS = HERE / "nets"
PREFS = HERE / "prefs.json"
PORT = 8765
DIARY_KEEP = 500
AWAY_S = 180
WIFI_EVERY = 20
NAMED_HOLD = 60
NEW_HOLD = 2 * 3600
BLE_EVERY = 60
CREATE = getattr(subprocess, "CREATE_NO_WINDOW", 0)

lock = threading.Lock()
state = {
    "ssid": "",
    "ip": "",
    "mask": "255.255.255.0",
    "gw": "",
    "rssi": None,
    "aps": [],
    "scanning_aps": False,
    "profiles": [],
    "watching": False,
    "sweeping": False,
    "refreshing": False,
    "sweep_again": False,
    "primed": False,
    "devices": {},
    "ble": [],
    "ble_busy": False,
    "ble_error": "",
    "diary": [],
    "join_error": "",
    "radios": "wifi",
    "sweep_at": 0,
    "ble_at": 0,
    "ble_track": {},
    "ble_primed": False,
    "book": {},
    "alerts_on": True,
    "net_names": {},
    "remote_on": False,
    "remote_key": "",
    "remote_url": "",
    "remote_status": "Off",
    "remote_last": "",
    "push_priv": None,
    "push_pem": "",
    "push_pub": "",
    "push_subs": [],
    "boot_memory": set(),
    "memory_ready": False,
    "flash": None,
    "flash_seq": 0,
    "net_ssid": "",
    "sound": True,
}


def load_oui():
    path = ROOT.parent / "src" / "oui.cpp"
    vendors, pairs = [], []
    if not path.exists():
        return vendors, {}
    text = path.read_text(encoding="utf-8", errors="replace")
    block = text.split("kVendor[]", 1)[-1].split(";", 1)[0]
    vendors = re.findall(r'"([^"]+)"', block)
    table = {}
    for a, b, c, i in re.findall(
        r"\{0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+),\s*(\d+)\}",
        text,
    ):
        idx = int(i)
        if 0 <= idx < len(vendors):
            table[(int(a, 16), int(b, 16), int(c, 16))] = vendors[idx]
    return vendors, table


_, OUI = load_oui()


def run(args, timeout=20):
    try:
        p = subprocess.run(
            args,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        return (p.stdout or "") + (p.stderr or ""), p.returncode
    except (OSError, subprocess.TimeoutExpired) as exc:
        return str(exc), 1


def local_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except OSError:
        return ""
    finally:
        s.close()


def read_net():
    ip = local_ip()
    mask, gw = "255.255.255.0", ""
    text, _ = run(["ipconfig"], timeout=8)
    blocks = re.split(r"\r?\n\s*\r?\n", text)
    for block in blocks:
        if not ip or ip not in block:
            continue
        for line in block.splitlines():
            if ":" not in line:
                continue
            key, val = line.split(":", 1)
            key, val = key.lower(), val.strip()
            if "mask" in key or "mscara" in key or "máscara" in key:
                found = re.search(r"\d+\.\d+\.\d+\.\d+", val)
                if found:
                    mask = found.group(0)
            if "gateway" in key or "enlace" in key:
                found = re.search(r"\d+\.\d+\.\d+\.\d+", val)
                if found:
                    gw = found.group(0)
        break
    return ip, mask, gw


def parse_interface(text):
    ssid, rssi, connected = "", None, False
    for line in text.splitlines():
        if ":" not in line:
            continue
        key, val = line.split(":", 1)
        key, val = key.strip().lower(), val.strip()
        if key == "ssid":
            ssid = val
        elif key == "rssi":
            try:
                rssi = int(val)
            except ValueError:
                pass
        elif key in ("estado", "state"):
            connected = val.lower() in ("conectado", "connected")
    if not connected:
        ssid = ""
    return ssid, rssi


def parse_networks(text):
    aps = []
    cur = None
    for line in text.splitlines():
        m = re.match(r"\s*SSID\s+\d+\s*:\s*(.*)$", line)
        if m:
            if cur and cur["ssid"]:
                aps.append(cur)
            cur = {"ssid": m.group(1).strip(), "rssi": -90, "open": False, "auth": ""}
            continue
        if cur is None or ":" not in line:
            continue
        key, val = line.split(":", 1)
        key, val = key.strip().lower(), val.strip()
        if key.startswith("autentic") or key.startswith("authentication"):
            cur["auth"] = val
            low = val.lower()
            cur["open"] = low in ("open", "abierta") or low.startswith("open")
        if key.startswith("señal") or key.startswith("senal") or key.startswith("signal"):
            found = re.search(r"\d+", val)
            if found:
                pct = int(found.group(0))
                cur["rssi"] = int(pct / 2) - 100
    if cur and cur["ssid"]:
        aps.append(cur)
    best = {}
    for ap in aps:
        prev = best.get(ap["ssid"])
        if prev is None or ap["rssi"] > prev["rssi"]:
            best[ap["ssid"]] = ap
    return list(best.values())


def parse_profiles(text):
    names = []
    for line in text.splitlines():
        low = line.lower()
        if ":" not in line:
            continue
        if "all user profile" in low or "perfil de todos" in low:
            names.append(line.split(":", 1)[1].strip())
    return names


def refresh_radio():
    iface, _ = run(["netsh", "wlan", "show", "interfaces"], timeout=8)
    ssid, rssi = parse_interface(iface)
    ip, mask, gw = read_net()
    with lock:
        state["ssid"] = ssid
        state["rssi"] = rssi
        state["ip"] = ip
        state["mask"] = mask
        state["gw"] = gw
    return ssid


def refresh_aps():
    with lock:
        state["scanning_aps"] = True
    text, _ = run(["netsh", "wlan", "show", "networks", "mode=bssid"], timeout=25)
    profiles, _ = run(["netsh", "wlan", "show", "profiles"], timeout=8)
    saved = parse_profiles(profiles)
    aps = parse_networks(text)
    refresh_radio()
    with lock:
        ssid = state["ssid"]
        rssi = state["rssi"]
        known = {a["ssid"] for a in aps}
        if ssid and ssid not in known:
            aps.append({"ssid": ssid, "rssi": rssi if rssi is not None else -60, "open": False, "auth": ""})
        for ap in aps:
            ap["connected"] = ap["ssid"] == ssid and bool(ssid)
            ap["saved"] = ap["ssid"] in saved
            if ap["connected"] and rssi is not None:
                ap["rssi"] = rssi
        aps.sort(key=lambda a: (not a["connected"], not a["saved"], -a["rssi"]))
        state["aps"] = aps
        state["profiles"] = saved
        state["scanning_aps"] = False


def mac_norm(raw):
    hexes = re.findall(r"[0-9A-Fa-f]{2}", raw or "")
    if len(hexes) != 6:
        return ""
    return ":".join(h.upper() for h in hexes)


def guess_for(mac, ip, gw):
    if gw and ip == gw:
        return "Router"
    parts = mac.split(":")
    if len(parts) != 6:
        return "Unknown"
    a, b, c = (int(parts[0], 16), int(parts[1], 16), int(parts[2], 16))
    if a & 0x02:
        return "Phone/tablet"
    return OUI.get((a, b, c), "Unknown")


PERSON = {
    "Phone/tablet", "Phone/PC", "Apple", "Samsung", "Google", "Xiaomi", "Huawei", "Motorola",
    "Nokia", "Intel", "Microsoft", "Dell", "HP", "Lenovo", "Asus",
}


def interesting(cur):
    if cur.get("name"):
        return True
    return (cur.get("guess") or "") in PERSON


def alarm_level(val):
    try:
        n = int(val)
    except (TypeError, ValueError):
        n = 1 if val else 0
    return 1 if n else 0


def ssid_key(ssid):
    key = re.sub(r"[^A-Za-z0-9._-]+", "_", (ssid or "").strip())[:40]
    return key or "_"


def net_folder(ssid):
    folder = NETS / ssid_key(ssid)
    folder.mkdir(parents=True, exist_ok=True)
    return folder


def migrate_legacy(ssid):
    folder = net_folder(ssid)
    dest_seen = folder / "seen.txt"
    if dest_seen.exists() or (folder / "diary.json").exists() or (folder / "last.txt").exists():
        return
    for src, name in ((SEEN, "seen.txt"), (DIARY, "diary.json"), (LAST, "last.txt")):
        if src.exists():
            try:
                (folder / name).write_bytes(src.read_bytes())
            except OSError:
                pass


def load_prefs():
    data = {}
    if PREFS.exists():
        try:
            data = json.loads(PREFS.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            data = {}
    if not isinstance(data, dict):
        data = {}
    return bool(data.get("sound", True)), data.get("alerts", True) is not False


def save_prefs():
    with lock:
        payload = {
            "sound": bool(state["sound"]),
            "alerts": bool(state.get("alerts_on", True)),
        }
    try:
        PREFS.write_text(json.dumps(payload), encoding="utf-8")
    except OSError:
        pass


def read_book(path):
    book = {}
    if not path.exists():
        return book
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        bits = line.split(",")
        if len(bits) < 4:
            continue
        mac = mac_norm(bits[0])
        if not mac:
            continue
        alarm = alarm_level(bits[4].strip() if len(bits) > 4 else 0)
        kind = bits[5].strip() if len(bits) > 5 and bits[5].strip() in ("wifi", "ble") else "wifi"
        book[mac] = {
            "name": bits[3].strip(),
            "guess": bits[2].strip() or "Unknown",
            "ip": bits[1].strip(),
            "alarm": alarm,
            "kind": kind,
        }
    return book


def load_seen():
    return read_book(net_folder(state.get("net_ssid") or "") / "seen.txt")


def load_seen_for(ssid):
    return read_book(net_folder(ssid) / "seen.txt")


def save_seen():
    with lock:
        book = state["book"]
        folder = net_folder(state.get("net_ssid") or "")
        for d in state["devices"].values():
            if not (d.get("known") or d.get("name") or d.get("alarm")):
                continue
            rec = book.setdefault(d["mac"], {"name": "", "alarm": 0, "kind": "wifi", "guess": "", "ip": ""})
            rec["name"] = d.get("name") or rec.get("name") or ""
            rec["guess"] = d.get("guess") or rec.get("guess") or "Unknown"
            rec["ip"] = d.get("ip") or rec.get("ip") or ""
            rec["kind"] = "wifi"
            rec["alarm"] = max(alarm_level(rec.get("alarm")), alarm_level(d.get("alarm")))
        rows = []
        for mac, rec in sorted(book.items()):
            name = (rec.get("name") or "").replace(",", " ").replace("\n", " ")
            guess = (rec.get("guess") or "Unknown").replace(",", " ")
            ip = (rec.get("ip") or "").replace(",", "")
            kind = rec.get("kind") if rec.get("kind") in ("wifi", "ble") else "wifi"
            rows.append(f"{mac},{ip},{guess},{name},{alarm_level(rec.get('alarm'))},{kind}")
    try:
        (folder / "seen.txt").write_text("\n".join(rows) + ("\n" if rows else ""), encoding="utf-8")
    except OSError:
        pass


def read_diary(path):
    if not path.exists():
        return []
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return []
    if not isinstance(data, list):
        return []
    for item in data:
        item.setdefault("via", "wifi")
        item.setdefault("bell", False)
    return data[-DIARY_KEEP:]


def load_diary():
    return read_diary(net_folder(state.get("net_ssid") or "") / "diary.json")


def load_diary_for(ssid):
    return read_diary(net_folder(ssid) / "diary.json")


def names_path():
    NETS.mkdir(parents=True, exist_ok=True)
    return NETS / "names.json"


def load_net_names():
    data = {}
    try:
        data = json.loads(names_path().read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        data = {}
    if not isinstance(data, dict):
        data = {}
    clean = {str(k)[:32]: str(v)[:16] for k, v in data.items() if str(v).strip()}
    with lock:
        state["net_names"] = clean


def set_net_name(ssid, name):
    ssid = str(ssid or "").strip()[:32]
    name = re.sub(r"\s+", " ", str(name or "")).strip()[:16]
    if not ssid:
        return False
    with lock:
        names = dict(state.get("net_names") or {})
        if name and name != ssid:
            names[ssid] = name
        else:
            names.pop(ssid, None)
        state["net_names"] = names
    try:
        names_path().write_text(json.dumps(names, ensure_ascii=False), encoding="utf-8")
    except OSError:
        pass
    return True


def set_alerts(on):
    with lock:
        state["alerts_on"] = bool(on)
    save_prefs()


CLOUDFLARED_URL = "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-amd64.exe"


def new_key():
    alphabet = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789"
    rng = random.SystemRandom()
    return "".join(rng.choice(alphabet) for _ in range(24))


def load_remote():
    data = {}
    if REMOTE.exists():
        try:
            data = json.loads(REMOTE.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            data = {}
    if not isinstance(data, dict):
        data = {}
    key = str(data.get("key") or "")
    if not re.fullmatch(r"[A-Za-z0-9]{20,40}", key):
        key = new_key()
    with lock:
        state["remote_on"] = bool(data.get("on"))
        state["remote_key"] = key
        state["remote_last"] = str(data.get("last") or "")
    save_remote()


def save_remote():
    with lock:
        data = {
            "on": bool(state.get("remote_on")),
            "key": state.get("remote_key") or "",
            "last": state.get("remote_last") or "",
        }
    try:
        REMOTE.write_text(json.dumps(data), encoding="utf-8")
    except OSError:
        pass


def remote_link():
    with lock:
        url = state.get("remote_url") or ""
        key = state.get("remote_key") or ""
    if not url or not key:
        return ""
    return url + "/m?k=" + key


def qr_rows(link):
    if not link:
        return []
    try:
        if str(VENDOR) not in sys.path:
            sys.path.insert(0, str(VENDOR))
        import segno
        code = segno.make(link, error="m")
        return ["".join("1" if cell else "0" for cell in row) for row in code.matrix]
    except Exception:
        return []


def find_cloudflared():
    local = HERE / "bin" / "cloudflared.exe"
    if local.exists() and local.stat().st_size > 1_000_000:
        return local
    try:
        out = subprocess.run(
            ["where.exe", "cloudflared"], capture_output=True, text=True, timeout=5,
            creationflags=NO_WINDOW,
        ).stdout.strip().splitlines()
        if out and Path(out[0]).exists():
            return Path(out[0])
    except (OSError, subprocess.SubprocessError):
        pass
    return None


def fetch_cloudflared():
    dest = HERE / "bin" / "cloudflared.exe"
    dest.parent.mkdir(parents=True, exist_ok=True)
    part = dest.with_suffix(".part")
    with lock:
        state["remote_status"] = "Downloading"
    try:
        req = urllib.request.Request(CLOUDFLARED_URL, headers={"User-Agent": "meta-radar"})
        with urllib.request.urlopen(req, timeout=60) as resp, open(part, "wb") as fh:
            while True:
                chunk = resp.read(1 << 16)
                if not chunk:
                    break
                fh.write(chunk)
        if part.stat().st_size < 1_000_000:
            raise OSError("short download")
        part.replace(dest)
        return dest
    except (OSError, ValueError):
        try:
            part.unlink()
        except OSError:
            pass
        return None


METRICS = "127.0.0.1:%d" % (PORT + 1)


def metrics_get(path, timeout=3):
    try:
        with urllib.request.urlopen("http://%s%s" % (METRICS, path), timeout=timeout) as resp:
            return resp.status, resp.read().decode("utf-8", "replace")
    except (OSError, ValueError):
        return 0, ""


def tunnel_host():
    code, body = metrics_get("/quicktunnel")
    if code != 200:
        return ""
    try:
        host = str(json.loads(body).get("hostname") or "")
    except (json.JSONDecodeError, AttributeError):
        return ""
    return host if re.fullmatch(r"[a-z0-9-]+\.trycloudflare\.com", host) else ""


def tunnel_ready():
    code, _ = metrics_get("/ready")
    return code == 200


def kill_tunnels():
    script = (
        "Get-CimInstance Win32_Process -Filter \"Name='cloudflared.exe'\" | "
        "Where-Object { $_.CommandLine -like '*127.0.0.1:%d*' } | "
        "ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }" % PORT
    )
    try:
        subprocess.run(
            ["powershell", "-NoProfile", "-Command", script],
            capture_output=True, timeout=15, creationflags=NO_WINDOW,
        )
    except (OSError, subprocess.SubprocessError):
        pass


def stop_tunnel():
    kill_tunnels()
    with lock:
        state["remote_url"] = ""


def doh_ips(host):
    try:
        req = urllib.request.Request(
            "https://1.1.1.1/dns-query?name=%s&type=A" % urllib.parse.quote(host),
            headers={"Accept": "application/dns-json"},
        )
        with urllib.request.urlopen(req, timeout=6) as resp:
            data = json.loads(resp.read().decode("utf-8", "replace"))
    except (OSError, ValueError):
        return None
    return [a["data"] for a in data.get("Answer") or [] if a.get("type") == 1]


def ping_via(ip, host):
    ctx = ssl.create_default_context()
    try:
        with socket.create_connection((ip, 443), timeout=8) as raw:
            with ctx.wrap_socket(raw, server_hostname=host) as s:
                s.sendall(("GET /api/ping HTTP/1.1\r\nHost: %s\r\nUser-Agent: meta-radar\r\n"
                           "Connection: close\r\n\r\n" % host).encode())
                buf = b""
                while len(buf) < 65536:
                    chunk = s.recv(4096)
                    if not chunk:
                        break
                    buf += chunk
    except (OSError, ssl.SSLError):
        return False
    return buf.startswith(b"HTTP/1.1 200") and b"radar" in buf


def public_ok(url):
    host = url.split("://", 1)[-1]
    ips = doh_ips(host)
    if ips is not None:
        # Asking the system resolver too early caches "no such host" for minutes.
        return any(ping_via(ip, host) for ip in ips[:2])
    try:
        req = urllib.request.Request(url + "/api/ping", headers={"User-Agent": "meta-radar"})
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status == 200 and b"radar" in resp.read()
    except (OSError, ValueError):
        return False


def start_tunnel():
    exe = find_cloudflared() or fetch_cloudflared()
    if exe is None:
        with lock:
            state["remote_status"] = "Download failed"
        return False
    with lock:
        state["remote_status"] = "Starting"
    flags = getattr(subprocess, "DETACHED_PROCESS", 0) | getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)
    try:
        subprocess.Popen(
            [str(exe), "tunnel", "--no-autoupdate", "--metrics", METRICS,
             "--url", "http://127.0.0.1:%d" % PORT],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL,
            creationflags=flags, close_fds=True,
        )
    except OSError:
        with lock:
            state["remote_status"] = "Could not start"
        return False
    return True


def bring_up():
    host = ""
    for _ in range(8):
        host = tunnel_host()
        if host:
            break
        time.sleep(1)
    if not host:
        kill_tunnels()
        if not start_tunnel():
            return False
        for _ in range(45):
            time.sleep(1)
            host = tunnel_host()
            if host:
                break
            with lock:
                if not state.get("remote_on"):
                    return False
        if not host:
            kill_tunnels()
            with lock:
                state["remote_status"] = "No tunnel"
            return False
    url = "https://" + host
    with lock:
        state["remote_status"] = "Checking"
    for _ in range(45):
        if public_ok(url):
            break
        time.sleep(2)
        with lock:
            if not state.get("remote_on"):
                return False
    else:
        with lock:
            state["remote_status"] = "Not reachable"
        kill_tunnels()
        return False
    with lock:
        state["remote_url"] = url
        state["remote_status"] = "Online"
        changed = state.get("remote_last") != url
        state["remote_last"] = url
    save_remote()
    if changed:
        push_all("Remote watch", "New link. Tap to open the radar.", tag="link", url=remote_link())
    return True


def keep_awake(on):
    try:
        flags = 0x80000000 | (0x00000001 if on else 0)
        ctypes.windll.kernel32.SetThreadExecutionState(flags)
    except (AttributeError, OSError):
        pass


def remote_loop():
    keep_awake(True)
    time.sleep(3)
    with lock:
        want = bool(state.get("remote_on"))
    if not want:
        kill_tunnels()
    misses = 0
    while True:
        with lock:
            want = bool(state.get("remote_on"))
            url = state.get("remote_url") or ""
        if want and not url:
            if not bring_up():
                time.sleep(15)
            misses = 0
            continue
        if want and url:
            if tunnel_ready() and tunnel_host() == url[8:]:
                misses = 0
            else:
                misses += 1
                if misses >= 3:
                    with lock:
                        state["remote_url"] = ""
                        state["remote_status"] = "Reconnecting"
                    misses = 0
            time.sleep(10)
            continue
        with lock:
            state["remote_status"] = "Off"
        time.sleep(2)


def b64u(raw):
    return base64.urlsafe_b64encode(raw).rstrip(b"=").decode("ascii")


def unb64u(text):
    text = str(text or "")
    return base64.urlsafe_b64decode(text + "=" * (-len(text) % 4))


def load_push():
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    data = {}
    if PUSH.exists():
        try:
            data = json.loads(PUSH.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            data = {}
    if not isinstance(data, dict):
        data = {}
    priv = None
    pem = str(data.get("vapid") or "")
    if pem:
        try:
            priv = serialization.load_pem_private_key(pem.encode(), password=None)
        except (ValueError, TypeError):
            priv = None
    if priv is None:
        priv = ec.generate_private_key(ec.SECP256R1())
        pem = priv.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.PKCS8,
            serialization.NoEncryption(),
        ).decode()
    pub = priv.public_key().public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
    )
    subs = [s for s in (data.get("subs") or []) if isinstance(s, dict) and s.get("endpoint")]
    with lock:
        state["push_priv"] = priv
        state["push_pem"] = pem
        state["push_pub"] = b64u(pub)
        state["push_subs"] = subs
    save_push()


def save_push():
    with lock:
        data = {"vapid": state.get("push_pem") or "", "subs": list(state.get("push_subs") or [])}
    try:
        PUSH.write_text(json.dumps(data), encoding="utf-8")
    except OSError:
        pass


def vapid_header(endpoint):
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

    parts = urllib.parse.urlsplit(endpoint)
    claims = {
        "aud": "%s://%s" % (parts.scheme, parts.netloc),
        "exp": int(time.time()) + 12 * 3600,
        "sub": "mailto:radar@meta-radar.local",
    }
    head = b64u(json.dumps({"typ": "JWT", "alg": "ES256"}, separators=(",", ":")).encode())
    body = b64u(json.dumps(claims, separators=(",", ":")).encode())
    signing = (head + "." + body).encode()
    with lock:
        priv = state["push_priv"]
        pub = state["push_pub"]
    r, s = decode_dss_signature(priv.sign(signing, ec.ECDSA(hashes.SHA256())))
    sig = b64u(r.to_bytes(32, "big") + s.to_bytes(32, "big"))
    return "vapid t=%s.%s, k=%s" % (signing.decode(), sig, pub)


def encrypt_push(sub, payload):
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM

    keys = sub.get("keys") or {}
    ua_pub = unb64u(keys.get("p256dh"))
    auth = unb64u(keys.get("auth"))
    peer = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), ua_pub)
    eph = ec.generate_private_key(ec.SECP256R1())
    as_pub = eph.public_key().public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
    )
    shared = eph.exchange(ec.ECDH(), peer)

    def hkdf(salt, ikm, info, size):
        prk = hmac.new(salt, ikm, hashlib.sha256).digest()
        return hmac.new(prk, info + b"\x01", hashlib.sha256).digest()[:size]

    ikm = hkdf(auth, shared, b"WebPush: info\x00" + ua_pub + as_pub, 32)
    salt = os.urandom(16)
    cek = hkdf(salt, ikm, b"Content-Encoding: aes128gcm\x00", 16)
    nonce = hkdf(salt, ikm, b"Content-Encoding: nonce\x00", 12)
    sealed = AESGCM(cek).encrypt(nonce, payload + b"\x02", None)
    return salt + (4096).to_bytes(4, "big") + bytes([len(as_pub)]) + as_pub + sealed


def push_one(sub, payload):
    try:
        body = encrypt_push(sub, payload)
        req = urllib.request.Request(
            sub["endpoint"],
            data=body,
            method="POST",
            headers={
                "Authorization": vapid_header(sub["endpoint"]),
                "Content-Encoding": "aes128gcm",
                "Content-Type": "application/octet-stream",
                "TTL": "3600",
                "Urgency": "high",
            },
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            return resp.status
    except urllib.error.HTTPError as exc:
        return exc.code
    except (OSError, ValueError):
        return 0


def push_all(title, body, tag="radar", url=""):
    with lock:
        subs = list(state.get("push_subs") or [])
        if state.get("push_priv") is None:
            return
    if not subs:
        return
    payload = json.dumps(
        {"title": title, "body": body, "tag": tag, "url": url or remote_link(), "ts": int(time.time())}
    ).encode()

    def send():
        dead = []
        for sub in subs:
            code = push_one(sub, payload)
            if code in (404, 410):
                dead.append(sub["endpoint"])
        if dead:
            with lock:
                state["push_subs"] = [s for s in state["push_subs"] if s["endpoint"] not in dead]
            save_push()

    threading.Thread(target=send, daemon=True).start()


def add_sub(sub):
    if not isinstance(sub, dict):
        return False
    endpoint = str(sub.get("endpoint") or "")
    keys = sub.get("keys") or {}
    if not endpoint.startswith("https://") or not keys.get("p256dh") or not keys.get("auth"):
        return False
    clean = {"endpoint": endpoint[:600], "keys": {"p256dh": str(keys["p256dh"])[:200], "auth": str(keys["auth"])[:60]}}
    with lock:
        subs = [s for s in state.get("push_subs") or [] if s["endpoint"] != endpoint]
        subs.append(clean)
        state["push_subs"] = subs[-10:]
    save_push()
    return True


def drop_sub(endpoint):
    with lock:
        state["push_subs"] = [s for s in state.get("push_subs") or [] if s["endpoint"] != endpoint]
    save_push()


def read_memory(path):
    if not path.exists():
        return set(), False
    macs = set()
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        mac = mac_norm(line.strip())
        if mac:
            macs.add(mac)
    return macs, bool(macs)


def load_memory():
    return read_memory(net_folder(state.get("net_ssid") or "") / "last.txt")


def load_memory_for(ssid):
    return read_memory(net_folder(ssid) / "last.txt")


def save_memory(macs):
    if not macs:
        return
    with lock:
        path = net_folder(state.get("net_ssid") or "") / "last.txt"
    try:
        path.write_text("\n".join(sorted(macs)) + "\n", encoding="utf-8")
    except OSError:
        pass


def hydrate_book_unlocked(book):
    devices = {}
    for mac, rec in book.items():
        if rec.get("kind") == "ble":
            continue
        devices[mac] = {
            "mac": mac,
            "ip": rec.get("ip") or "",
            "guess": rec.get("guess") or "Unknown",
            "name": rec.get("name") or "",
            "alarm": alarm_level(rec.get("alarm")),
            "kind": "wifi",
            "home": False,
            "known": True,
            "fresh": False,
            "was_away": False,
            "last": 0,
        }
    return devices


def switch_network(ssid):
    ssid = (ssid or "").strip()
    if not ssid:
        return
    with lock:
        prev = state.get("net_ssid") or ""
        same = ssid_key(prev) == ssid_key(ssid) and bool(prev)
    if same:
        with lock:
            state["net_ssid"] = ssid
            empty = not state["book"]
        if not empty:
            return
    if prev:
        save_seen()
    migrate_legacy(ssid)
    book = load_seen_for(ssid)
    diary = load_diary_for(ssid)
    memory, ready = load_memory_for(ssid)
    if not ready and book:
        memory = set(book.keys())
        ready = True
    with lock:
        state["net_ssid"] = ssid
        state["book"] = book
        state["diary"] = diary
        state["boot_memory"] = memory
        state["memory_ready"] = ready
        state["devices"] = hydrate_book_unlocked(book)
        state["primed"] = False
        state["flash"] = None
        state["ble"] = []
        state["ble_track"] = {}
        state["ble_primed"] = False


def log_event(kind, text, via="wifi", bell=False, mac="", push=False, unknown=False):
    unnamed_ping = False
    with lock:
        named = bool((state["book"].get(mac) or {}).get("name")) if mac else False
        unnamed_ping = bool(mac and kind == "in" and not unknown and not named)
        if mac and kind == "in" and not unknown and not unnamed_ping:
            now_s = int(time.time())
            for i in range(len(state["diary"]) - 1, -1, -1):
                prev = state["diary"][i]
                if prev.get("mac") != mac or prev.get("kind") not in ("in", "out"):
                    continue
                if prev.get("kind") == "out" and now_s - int(prev.get("epoch") or 0) < 180:
                    del state["diary"][i]
                    diary = list(state["diary"])
                    path = net_folder(state.get("net_ssid") or "") / "diary.json"
                    try:
                        path.write_text(json.dumps(diary), encoding="utf-8")
                    except OSError:
                        pass
                    return
                if prev.get("kind") == kind:
                    return
                break
        armed = alarm_level((state["book"].get(mac) or {}).get("alarm")) >= 1
        if not state.get("alerts_on", True):
            push = False
            if bell and not armed and not unknown:
                bell = False
    item = {
        "epoch": int(time.time()),
        "kind": kind,
        "text": text[:40],
        "via": via if via in ("wifi", "ble") else "wifi",
        "bell": bool(bell),
        "mac": mac,
        "new": bool(unknown),
    }
    with lock:
        if bell:
            persist = (not unknown) and alarm_level((state["book"].get(mac) or {}).get("alarm")) >= 1
            state["flash_seq"] = int(state.get("flash_seq") or 0) + 1
            state["flash"] = {
                "name": item["text"],
                "arrived": kind == "in",
                "epoch": item["epoch"],
                "nid": state["flash_seq"],
                "mac": mac,
                "new": bool(unknown),
                "persist": persist,
                "until": time.time() + 30,
            }
        if unnamed_ping:
            return
        state["diary"].append(item)
        state["diary"] = state["diary"][-DIARY_KEEP:]
        diary = list(state["diary"])
        path = net_folder(state.get("net_ssid") or "") / "diary.json"
    try:
        path.write_text(json.dumps(diary), encoding="utf-8")
    except OSError:
        pass
    if push or (bell and unknown):
        when = time.strftime("%H:%M", time.localtime(item["epoch"]))
        with lock:
            ssid = state.get("ssid") or ""
        if unknown:
            title = "NEW device: " + text
        else:
            title = text + (" joined" if kind == "in" else " left")
        push_all(title, "%s · %s · %s" % (when, ssid, "Bluetooth" if item["via"] == "ble" else "Wi-Fi"), tag=mac or "radar")


def subnet_hosts():
    with lock:
        ip, mask = state["ip"], state["mask"]
    if not ip:
        return [], ""
    try:
        net = ipaddress.ip_network(f"{ip}/{mask}", strict=False)
    except ValueError:
        net = ipaddress.ip_network(f"{ip}/24", strict=False)
    if net.prefixlen < 24:
        try:
            net = ipaddress.ip_network(f"{ip}/24", strict=False)
        except ValueError:
            return [], ip
    hosts = [str(h) for h in net.hosts() if str(h) != ip]
    return hosts, ip


def probe(ip, wait_ms=400, count=1, timeout=2):
    try:
        proc = subprocess.run(
            ["ping", "-n", str(count), "-w", str(wait_ms), ip],
            capture_output=True,
            timeout=timeout,
            creationflags=CREATE,
            text=True,
            errors="replace",
        )
    except (OSError, subprocess.TimeoutExpired):
        return False
    blob = ((proc.stdout or "") + (proc.stderr or "")).lower()
    return "ttl=" in blob


def probe_patient(ip):
    return probe(ip, wait_ms=1500, count=2, timeout=6)


def read_neighbors(own):
    ps = (
        "Get-NetNeighbor -AddressFamily IPv4 | "
        "Select-Object IPAddress,LinkLayerAddress,State | "
        "ConvertTo-Csv -NoTypeInformation"
    )
    text, code = run(["powershell", "-NoProfile", "-Command", ps], timeout=15)
    rows = []
    if code == 0 and "IPAddress" in text:
        reader = csv.DictReader(io.StringIO(text))
        for rec in reader:
            ip = (rec.get("IPAddress") or "").strip()
            mac = mac_norm(rec.get("LinkLayerAddress") or "")
            if ip == own or not mac:
                continue
            if mac.startswith("01:00:5E") or mac in ("FF:FF:FF:FF:FF:FF", "00:00:00:00:00:00"):
                continue
            rows.append((ip, mac, (rec.get("State") or "").strip().lower()))
        return rows
    text, _ = run(["arp", "-a"], timeout=8)
    for ip, mac, kind in re.findall(
        r"(\d+\.\d+\.\d+\.\d+)\s+([0-9A-Fa-f-]{17})\s+(\S+)",
        text,
    ):
        low = kind.lower()
        if low in ("invalid", "no", "invalido", "inválido", "stale", "unreachable", "permanent"):
            continue
        nice = mac_norm(mac)
        if not nice or nice.startswith("01:00:5E") or nice == "FF:FF:FF:FF:FF:FF":
            continue
        if nice == "00:00:00:00:00:00" or ip == own:
            continue
        rows.append((ip, nice, low))
    return rows


def local_admin(mac):
    try:
        return bool(int(mac.split(":")[0], 16) & 0x02)
    except (ValueError, IndexError):
        return False


def adopt_same_ip(devs, book, mac, ip, now):
    """A phone that reconnects often keeps the IP and changes the MAC."""
    if not ip or not local_admin(mac):
        return False
    for old_mac, old in list(devs.items()):
        if old_mac == mac or old.get("ip") != ip:
            continue
        if not local_admin(old_mac):
            continue
        if now - old.get("last", 0) > 600:
            continue
        new = devs[mac]
        old_book = book.get(old_mac, {})
        if old.get("name") and not new.get("name"):
            new["name"] = old["name"]
        if old_book.get("name") and not new.get("name"):
            new["name"] = old_book["name"]
        alarm = bool(old_book.get("alarm") or old.get("alarm"))
        rec = book.setdefault(mac, {"name": "", "alarm": False, "kind": "wifi", "guess": "", "ip": ip})
        rec["name"] = new.get("name") or rec.get("name") or ""
        rec["alarm"] = alarm or bool(rec.get("alarm"))
        rec["ip"] = ip
        rec["guess"] = new.get("guess") or rec.get("guess") or "Phone/tablet"
        new["alarm"] = bool(rec["alarm"])
        new["known"] = True
        new["fresh"] = False
        new["was_away"] = False
        old["home"] = False
        old["was_away"] = False
        old["fresh"] = False
        return True
    return False


def sweep_once(manual=False):
    with lock:
        if state["sweeping"]:
            if manual:
                state["sweep_again"] = True
                state["refreshing"] = True
            return
        state["sweeping"] = True
        state["refreshing"] = bool(manual)
        gw = state["gw"]
    hosts, own = subnet_hosts()
    try:
        if not own:
            return
        alive = set()
        with lock:
            seeded = time.time()
            for mac, rec in state["book"].items():
                if not rec.get("name") or mac in state["devices"]:
                    continue
                state["devices"][mac] = {
                    "mac": mac,
                    "ip": rec.get("ip") or "",
                    "guess": rec.get("guess") or "Unknown",
                    "name": rec.get("name") or "",
                    "alarm": alarm_level(rec.get("alarm")),
                    "kind": "wifi",
                    "home": True,
                    "known": True,
                    "fresh": False,
                    "was_away": False,
                    "last": seeded,
                    "misses": 0,
                }
            named_macs = {mac for mac, rec in state["book"].items() if rec.get("name")}
            named_macs.update(d["mac"] for d in state["devices"].values() if d.get("name"))
        if hosts:
            from concurrent.futures import ThreadPoolExecutor

            with ThreadPoolExecutor(max_workers=48) as pool:
                flags = list(pool.map(probe, hosts))
            alive = {ip for ip, ok in zip(hosts, flags) if ok}
        with lock:
            retry = []
            for d in state["devices"].values():
                if not d.get("home") or not interesting(d):
                    continue
                ip = d.get("ip") or ""
                if ip and ip not in alive:
                    retry.append(ip)
        if retry:
            from concurrent.futures import ThreadPoolExecutor

            with ThreadPoolExecutor(max_workers=8) as pool:
                flags = list(pool.map(probe_patient, retry))
            for ip, ok in zip(retry, flags):
                if ok:
                    alive.add(ip)
        soft = {"reachable", "delay", "probe"}
        hits = []
        for ip, mac, st in read_neighbors(own):
            if ip in alive or (mac in named_macs and st in soft):
                hits.append((ip, mac))
        try:
            net = ipaddress.ip_network(f"{own}/{state['mask']}", strict=False)
            if net.prefixlen < 24:
                net = ipaddress.ip_network(f"{own}/24", strict=False)
        except ValueError:
            net = None
        now = time.time()
        seen_macs = set()
        notes = []
        with lock:
            devs = state["devices"]
            book = state["book"]
            for ip, mac in hits:
                if net is not None and ipaddress.ip_address(ip) not in net:
                    continue
                seen_macs.add(mac)
                guess = guess_for(mac, ip, gw)
                cur = devs.get(mac)
                was_off = bool(cur.get("was_away")) if cur else False
                if cur is None:
                    saved = book.get(mac, {})
                    cur = {
                        "mac": mac,
                        "ip": ip,
                        "guess": guess,
                        "name": saved.get("name") or "",
                        "alarm": bool(saved.get("alarm")),
                        "kind": "wifi",
                        "home": False,
                        "known": mac in book,
                        "fresh": False,
                        "was_away": False,
                        "last": now,
                        "arrived": 0,
                    }
                    devs[mac] = cur
                prev_home = bool(cur.get("home"))
                cur["ip"] = ip
                cur["guess"] = guess
                cur["last"] = now
                if not prev_home:
                    # The first sweep is whoever was already here. Last is a later arrival.
                    cur["arrived"] = now if state["primed"] else 0
                cur["home"] = True
                cur["alarm"] = alarm_level(book.get(mac, {}).get("alarm"))
                if book.get(mac, {}).get("name"):
                    cur["name"] = book[mac]["name"]
                if adopt_same_ip(devs, book, mac, ip, now):
                    continue
                armed = alarm_level(book.get(mac, {}).get("alarm") or cur.get("alarm"))
                named = bool(cur.get("name"))
                label = cur["name"] or guess
                remembered = mac in state["boot_memory"] or mac in book
                first = not state["primed"]
                still_new = (not named) and now - float(cur.get("new_at") or 0) < NEW_HOLD
                if first:
                    cur["known"] = True
                    cur["was_away"] = False
                    if state["memory_ready"] and not remembered:
                        cur["fresh"] = True
                        cur["new_at"] = now
                        notes.append(("in", label, mac, True, False, True))
                    else:
                        cur["fresh"] = False
                elif not cur["known"] and not remembered:
                    cur["known"] = True
                    cur["fresh"] = True
                    cur["new_at"] = now
                    notes.append(("in", label, mac, True, False, True))
                elif was_off:
                    cur["was_away"] = False
                    cur["known"] = True
                    cur["fresh"] = still_new
                    notes.append(("in", label, mac, True, bool(armed), False))
                else:
                    cur["known"] = True
                    cur["fresh"] = still_new
                cur["misses"] = 0
            first = not state["primed"]
            if first:
                state["primed"] = True
            for mac, cur in devs.items():
                if mac in seen_macs:
                    continue
                if first:
                    if not cur.get("name"):
                        cur["home"] = False
                        cur["was_away"] = False
                        cur["misses"] = 0
                    continue
                if not cur["home"]:
                    continue
                if cur.get("name") and not manual:
                    silent = now - float(cur.get("last") or now)
                    if silent < NAMED_HOLD:
                        continue
                elif not cur.get("name"):
                    cur["misses"] = int(cur.get("misses") or 0) + 1
                    if cur["misses"] < (1 if manual else 2):
                        continue
                cur["home"] = False
                cur["was_away"] = True
                label = cur.get("name") or cur.get("guess") or "Device"
                armed = alarm_level(book.get(mac, {}).get("alarm") or cur.get("alarm"))
                if interesting(cur):
                    notes.append(("out", label, mac, True, bool(armed), False))
            state["sweep_at"] = int(now)
            home_macs = set(seen_macs)
        for kind, text, mac, bell, push, unknown in notes:
            log_event(kind, text, "wifi", bell, mac, push, unknown)
        save_seen()
        save_memory(home_macs)
    finally:
        with lock:
            again = bool(state.get("sweep_again"))
            state["sweep_again"] = False
            state["sweeping"] = False
            if not again:
                state["refreshing"] = False
        if again:
            threading.Thread(target=lambda: sweep_once(manual=True), daemon=True).start()


def watcher():
    next_wifi = 0
    next_ble = 0
    while True:
        now = time.time()
        with lock:
            linked = state["watching"]
            radios = state["radios"]
        if linked and radios in ("wifi", "both") and now >= next_wifi:
            sweep_once()
            next_wifi = time.time() + WIFI_EVERY
        if radios in ("ble", "both") and now >= next_ble:
            ble_scan()
            next_ble = time.time() + BLE_EVERY
        time.sleep(0.5)


def xml_escape(text):
    return (
        text.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )


def connect_profile(ssid, password, auth):
    ssid_now = refresh_radio()
    if ssid_now == ssid:
        return True, ""
    with lock:
        profiles = list(state["profiles"])
    if ssid not in profiles:
        if not password and "WPA3" not in (auth or "").upper() and auth:
            low = auth.lower()
            if low not in ("open", "abierta") and not low.startswith("open"):
                return False, "Password needed"
        authentication = "WPA2PSK"
        encryption = "AES"
        shared = ""
        if "WPA3" in (auth or "").upper():
            authentication = "WPA3SAE"
        if not password:
            authentication = "open"
            encryption = "none"
        else:
            shared = (
                "<sharedKey><keyType>passPhrase</keyType>"
                "<protected>false</protected>"
                f"<keyMaterial>{xml_escape(password)}</keyMaterial></sharedKey>"
            )
        xml = f"""<?xml version="1.0"?>
<WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
  <name>{xml_escape(ssid)}</name>
  <SSIDConfig><SSID><name>{xml_escape(ssid)}</name></SSID></SSIDConfig>
  <connectionType>ESS</connectionType>
  <connectionMode>manual</connectionMode>
  <MSM><security><authEncryption>
    <authentication>{authentication}</authentication>
    <encryption>{encryption}</encryption>
    <useOneX>false</useOneX>
  </authEncryption>{shared}</security></MSM>
</WLANProfile>
"""
        path = HERE / "_profile.xml"
        path.write_text(xml, encoding="utf-8")
        out, code = run(["netsh", "wlan", "add", "profile", f"filename={path}", "user=current"], timeout=15)
        try:
            path.unlink()
        except OSError:
            pass
        if code != 0:
            line = next((ln.strip() for ln in out.splitlines() if ln.strip()), "Could not save")
            return False, line[:80]
    out, code = run(["netsh", "wlan", "connect", f"name={ssid}", f"ssid={ssid}"], timeout=20)
    deadline = time.time() + 18
    while time.time() < deadline:
        if refresh_radio() == ssid:
            return True, ""
        time.sleep(0.4)
    line = next((ln.strip() for ln in out.splitlines() if ln.strip()), "Could not join")
    return False, line[:80]


def start_watching():
    with lock:
        state["watching"] = True
        state["join_error"] = ""
        state["flash"] = None
        state["primed"] = False


def note_ble(rows):
    now = time.time()
    notes = []
    with lock:
        book = state["book"]
        track = state["ble_track"]
        seen = set()
        for row in rows:
            mac = row["mac"]
            if not mac:
                continue
            seen.add(mac)
            saved = book.get(mac, {})
            row["name"] = saved.get("name") or ""
            row["alarm"] = bool(saved.get("alarm"))
            if saved.get("guess") and row.get("guess") in ("", "Bluetooth"):
                row["guess"] = saved["guess"]
            tr = track.get(mac)
            if tr is None:
                track[mac] = {"last": now, "home": True, "was_away": False}
                if state["ble_primed"]:
                    label = row["name"] or row.get("adv") or row.get("guess") or "Bluetooth"
                    notes.append(("in", label, mac, True, True))
            else:
                tr["last"] = now
                back = tr.get("was_away")
                tr["was_away"] = False
                tr["home"] = True
                if state["ble_primed"] and back and (row["name"] or row["alarm"]):
                    notes.append(("in", row["name"] or row.get("guess") or "Bluetooth", mac, bool(row["alarm"]), bool(row["alarm"])))
        if not state["ble_primed"]:
            state["ble_primed"] = True
        for mac, tr in track.items():
            if mac in seen:
                continue
            if tr.get("home") and now - tr.get("last", 0) > AWAY_S:
                tr["home"] = False
                tr["was_away"] = True
                saved = book.get(mac, {})
                if saved.get("name") or saved.get("alarm"):
                    notes.append(("out", saved.get("name") or "Bluetooth", mac, bool(saved.get("alarm")), bool(saved.get("alarm"))))
        state["ble"] = rows
        state["ble_at"] = int(now)
        state["ble_error"] = ""
    for kind, text, mac, bell, push in notes:
        log_event(kind, text, "ble", bell, mac, push)


def ble_scan():
    with lock:
        if state["ble_busy"]:
            return
        state["ble_busy"] = True
        state["ble_error"] = ""
    try:
        try:
            from bleak import BleakScanner
        except ImportError:
            proc = subprocess.run(
                ["py", "-3.11", "-m", "pip", "install", "bleak"],
                capture_output=True,
                text=True,
                timeout=180,
            )
            if proc.returncode != 0:
                with lock:
                    state["ble_error"] = "Bluetooth library missing"
                return
            from bleak import BleakScanner
        import asyncio

        async def once():
            return await BleakScanner.discover(timeout=4.0, return_adv=True)

        found = asyncio.run(once())
        rows = []
        pairs = []
        if isinstance(found, dict):
            for addr, pair in found.items():
                if isinstance(pair, tuple):
                    pairs.append((addr, pair[0], pair[1]))
                else:
                    pairs.append((addr, pair, None))
        else:
            for dev in found:
                pairs.append((getattr(dev, "address", ""), dev, None))
        for addr, dev, adv in pairs:
            name = ""
            rssi = None
            if adv is not None:
                name = getattr(adv, "local_name", "") or ""
                rssi = getattr(adv, "rssi", None)
            if not name:
                name = getattr(dev, "name", "") or ""
            if rssi is None:
                rssi = getattr(dev, "rssi", None)
            if (rssi is None or rssi < -85) and not name:
                continue
            rows.append(
                {
                    "mac": mac_norm(addr) or str(addr).upper(),
                    "ip": "",
                    "guess": name or "Bluetooth",
                    "name": "",
                    "adv": name,
                    "rssi": rssi if rssi is not None else -80,
                    "kind": "ble",
                    "home": True,
                    "fresh": False,
                }
            )
        rows.sort(key=lambda r: r["rssi"], reverse=True)
        note_ble(rows[:16])
    except Exception as exc:
        msg = str(exc)
        low = msg.lower()
        if "not powered" in low or "powered off" in low or "turned off" in low:
            msg = "Turn Bluetooth on"
        with lock:
            state["ble_error"] = (msg or "Bluetooth failed")[:80]
    finally:
        with lock:
            state["ble_busy"] = False


def public_state():
    with lock:
        book = state["book"]
        devs = []
        for d in state["devices"].values():
            saved = book.get(d["mac"], {})
            devs.append(
                {
                    "mac": d["mac"],
                    "ip": d["ip"],
                    "guess": d["guess"],
                    "name": d.get("name") or saved.get("name") or "",
                    "alarm": alarm_level(saved.get("alarm") or d.get("alarm")),
                    "kind": "wifi",
                    "home": bool(d["home"]),
                    "fresh": bool(d["fresh"]) and not (d.get("name") or saved.get("name")),
                    "known": d["known"],
                    "last": d.get("last") or 0,
                    "arrived": d.get("arrived") or 0,
                }
            )
        best = max((row["arrived"] for row in devs if row["home"]), default=0)
        for row in devs:
            row["last_one"] = bool(best and row["home"] and row["arrived"] == best)

        def tier(row):
            named = bool(row["name"])
            phone = (not named) and row["guess"] in ("Phone/tablet", "Phone/PC")
            if named and row["home"]:
                group = 0
            elif row["home"] and (row["fresh"] or row.get("last_one")):
                group = 1
            elif not row["home"] and not named:
                group = 2
            elif named:
                group = 3
            elif phone:
                group = 4
            else:
                group = 5
            recent = -(row["last"] or 0) if group in (1, 2, 3) else 0
            return (group, recent, row["guess"], row["mac"])

        devs.sort(key=tier)
        ble = []
        latest = {r.get("mac"): r for r in state["ble"] if r.get("mac")}
        macs = set(latest) | set(state["ble_track"])
        for mac in macs:
            row = latest.get(mac, {})
            tr = state["ble_track"].get(mac, {})
            saved = book.get(mac, {})
            home = mac in latest or bool(tr.get("home"))
            name = saved.get("name") or row.get("name") or ""
            if not home and not name and not saved.get("alarm"):
                continue
            ble.append(
                {
                    "mac": mac,
                    "ip": "",
                    "guess": row.get("guess") or saved.get("guess") or "Bluetooth",
                    "name": name,
                    "adv": row.get("adv") or "",
                    "rssi": row.get("rssi", -80),
                    "alarm": bool(saved.get("alarm")),
                    "kind": "ble",
                    "home": home,
                    "fresh": False,
                }
            )
        ble.sort(key=lambda d: (not d["home"], d["guess"], d["mac"]))
        saved_rows = []
        for mac, rec in sorted(book.items()):
            if not rec.get("name") and not rec.get("alarm"):
                continue
            saved_rows.append(
                {
                    "mac": mac,
                    "ip": rec.get("ip") or "",
                    "guess": rec.get("guess") or "Unknown",
                    "name": rec.get("name") or "",
                    "alarm": alarm_level(rec.get("alarm")),
                    "kind": rec.get("kind") or "wifi",
                }
            )
        flash = state.get("flash")
        if flash and time.time() > flash.get("until", 0):
            state["flash"] = None
            flash = None
        shown = None
        if flash:
            shown = {
                "name": flash.get("name") or "",
                "arrived": bool(flash.get("arrived")),
                "epoch": flash.get("epoch") or 0,
                "mac": flash.get("mac") or "",
                "nid": flash.get("nid") or flash.get("epoch") or 0,
                "new": bool(flash.get("new")),
                "persist": bool(flash.get("persist")),
            }
        names = dict(state.get("net_names") or {})
        return {
            "ssid": state["ssid"],
            "net_name": names.get(state["ssid"] or "", ""),
            "net_names": names,
            "now": int(time.time()),
            "every": WIFI_EVERY,
            "ip": state["ip"],
            "gw": state["gw"],
            "rssi": state["rssi"],
            "aps": state["aps"],
            "scanning_aps": state["scanning_aps"],
            "watching": state["watching"],
            "sweeping": state["sweeping"],
            "refreshing": bool(state.get("refreshing")),
            "primed": state["primed"],
            "radios": state["radios"],
            "sweep_at": state["sweep_at"],
            "ble_at": state["ble_at"],
            "devices": devs,
            "ble": ble,
            "saved": saved_rows,
            "ble_busy": state["ble_busy"],
            "ble_error": state["ble_error"],
            "diary": state["diary"],
            "join_error": state["join_error"],
            "alerts_on": bool(state.get("alerts_on", True)),
            "push_key": state.get("push_pub") or "",
            "push_count": len(state.get("push_subs") or []),
            "flash": shown,
            "sound": bool(state.get("sound", True)),
        }


REMOTE_POSTS = (
    "/api/sweep", "/api/alarm", "/api/name", "/api/alerts",
    "/api/push/subscribe", "/api/push/unsubscribe", "/api/push/test", "/api/flash/ack", "/api/netname",
)
OPEN_FILES = {
    "/sw.js": ("sw.js", "text/javascript; charset=utf-8"),
    "/icon.svg": ("icon.svg", "image/svg+xml"),
}
QR_CACHE = {"link": "", "rows": []}


def remote_public():
    link = remote_link()
    if link != QR_CACHE["link"]:
        QR_CACHE["link"] = link
        QR_CACHE["rows"] = qr_rows(link)
    with lock:
        return {
            "remote_on": bool(state.get("remote_on")),
            "remote_status": state.get("remote_status") or "Off",
            "remote_link": link,
            "remote_qr": QR_CACHE["rows"],
        }


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        return

    def _send(self, code, body, content="application/json", extra=None):
        raw = body if isinstance(body, bytes) else body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", content)
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Referrer-Policy", "no-referrer")
        if not self.is_remote():
            self.send_header("Access-Control-Allow-Origin", "*")
        for name, value in (extra or {}).items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(raw)

    def do_OPTIONS(self):
        self.send_response(204)
        if not self.is_remote():
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
            self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()

    def is_remote(self):
        for name in ("Cf-Connecting-Ip", "Cf-Ray", "X-Forwarded-For", "Cf-Visitor"):
            if self.headers.get(name):
                return True
        return self.client_address[0] not in ("127.0.0.1", "::1")

    def given_key(self):
        got = self.headers.get("X-Radar-Key") or ""
        if not got:
            query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
            got = (query.get("k") or [""])[0]
        return got.strip()

    def key_ok(self):
        with lock:
            key = state.get("remote_key") or ""
            on = bool(state.get("remote_on"))
        got = self.given_key()
        return on and bool(key) and bool(got) and hmac.compare_digest(got.encode(), key.encode())

    def _deny(self):
        self._send(403, '{"ok":false,"error":"expired"}')

    def _file(self, name, content):
        try:
            raw = (HERE / name).read_bytes()
        except OSError:
            self._send(404, '{"ok":false}')
            return
        extra = {"X-Frame-Options": "DENY"}
        if name == "sw.js":
            extra["Service-Worker-Allowed"] = "/"
        self._send(200, raw, content, extra)

    def _manifest(self):
        start = "/m"
        if self.key_ok():
            with lock:
                start = "/m?k=" + (state.get("remote_key") or "")
        data = {
            "name": "META RADAR PRESENCE",
            "short_name": "Radar Presence",
            "start_url": start,
            "scope": "/",
            "display": "standalone",
            "background_color": "#030806",
            "theme_color": "#030806",
            "icons": [{"src": "/icon.svg", "sizes": "any", "type": "image/svg+xml", "purpose": "any"}],
        }
        self._send(200, json.dumps(data), "application/manifest+json")

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        remote = self.is_remote()
        if path == "/api/ping":
            self._send(200, '{"ok":true,"app":"radar"}')
            return
        if path in ("/m", "/m/"):
            self._file("m.html", "text/html; charset=utf-8")
            return
        if path in OPEN_FILES:
            self._file(*OPEN_FILES[path])
            return
        if path == "/manifest.webmanifest":
            self._manifest()
            return
        if remote:
            if path == "/":
                self.send_response(302)
                self.send_header("Location", "/m")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            if not self.key_ok():
                self._deny()
                return
            if path == "/api/state":
                self._send(200, json.dumps(public_state()))
                return
            self._send(404, '{"ok":false}')
            return
        if path in ("/", "/index.html"):
            self._send(200, (HERE / "index.html").read_bytes(), "text/html; charset=utf-8")
            return
        if path == "/api/state":
            data = public_state()
            data.update(remote_public())
            self._send(200, json.dumps(data))
            return
        self._send(404, '{"ok":false}')

    def do_POST(self):
        path = self.path.split("?", 1)[0]
        length = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(min(length, 8000)) if length else b"{}"
        try:
            body = json.loads(raw.decode("utf-8") or "{}")
        except json.JSONDecodeError:
            body = {}
        if self.is_remote():
            if not self.key_ok():
                self._deny()
                return
            if path not in REMOTE_POSTS:
                self._send(403, '{"ok":false,"error":"Only from the radar PC"}')
                return
        if path == "/api/netname":
            ok = set_net_name(body.get("ssid"), body.get("name"))
            self._send(200, json.dumps({"ok": ok}))
            return
        if path == "/api/push/subscribe":
            ok = add_sub(body.get("sub"))
            self._send(200, json.dumps({"ok": ok}))
            return
        if path == "/api/push/unsubscribe":
            drop_sub(str(body.get("endpoint") or ""))
            self._send(200, '{"ok":true}')
            return
        if path == "/api/push/test":
            with lock:
                n = len(state.get("push_subs") or [])
            push_all("META RADAR PRESENCE", "Test. Alerts will look like this.", tag="test")
            self._send(200, json.dumps({"ok": n > 0, "phones": n}))
            return
        if path == "/api/remote":
            with lock:
                state["remote_on"] = bool(body.get("on"))
                if not state["remote_on"]:
                    state["remote_status"] = "Off"
            save_remote()
            if not body.get("on"):
                threading.Thread(target=stop_tunnel, daemon=True).start()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/remote/new":
            with lock:
                state["remote_key"] = new_key()
                state["push_subs"] = []
            save_remote()
            save_push()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/scan":
            threading.Thread(target=refresh_aps, daemon=True).start()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/join":
            ssid = str(body.get("ssid") or "")[:32]
            password = str(body.get("pass") or "")
            aps = public_state()["aps"]
            auth = ""
            for ap in aps:
                if ap["ssid"] == ssid:
                    auth = ap.get("auth") or ""
                    break
            ok, err = connect_profile(ssid, password, auth)
            if ok:
                switch_network(ssid)
                start_watching()
                threading.Thread(target=sweep_once, daemon=True).start()
                self._send(200, json.dumps({"ok": True}))
            else:
                with lock:
                    state["join_error"] = err
                self._send(200, json.dumps({"ok": False, "error": err}))
            return
        if path == "/api/sweep":
            with lock:
                on = state["watching"]
            if on:
                threading.Thread(target=lambda: sweep_once(manual=True), daemon=True).start()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/ble":
            threading.Thread(target=ble_scan, daemon=True).start()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/name":
            mac = mac_norm(str(body.get("mac") or ""))
            name = str(body.get("name") or "").strip()[:18]
            kind = "ble" if body.get("kind") == "ble" else "wifi"
            with lock:
                rec = state["book"].setdefault(
                    mac, {"name": "", "alarm": 0, "kind": kind, "guess": "", "ip": ""}
                )
                rec["name"] = name
                rec["kind"] = kind
                if name:
                    for item in state["diary"]:
                        if item.get("mac") == mac:
                            item["text"] = name
                try:
                    path = net_folder(state.get("net_ssid") or "") / "diary.json"
                    path.write_text(json.dumps(state["diary"][-DIARY_KEEP:]), encoding="utf-8")
                except OSError:
                    pass
                dev = state["devices"].get(mac)
                if dev is not None:
                    dev["name"] = name
                    dev["fresh"] = False
                    dev["known"] = True
                    rec["guess"] = dev.get("guess") or rec.get("guess") or ""
                    rec["ip"] = dev.get("ip") or rec.get("ip") or ""
                for row in state["ble"]:
                    if row.get("mac") == mac:
                        row["name"] = name
                        rec["guess"] = row.get("guess") or rec.get("guess") or ""
            save_seen()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/alarm":
            mac = mac_norm(str(body.get("mac") or ""))
            with lock:
                rec = state["book"].get(mac)
                if rec is None:
                    self._send(200, '{"ok":false}')
                    return
                rec["alarm"] = 0 if alarm_level(rec.get("alarm")) else 1
                dev = state["devices"].get(mac)
                if dev is not None:
                    dev["alarm"] = rec["alarm"]
            save_seen()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/alerts":
            set_alerts(bool(body.get("on")))
            self._send(200, '{"ok":true}')
            return
        if path == "/api/mode":
            radios = str(body.get("radios") or "")
            if radios not in ("wifi", "ble", "both", "off"):
                radios = "wifi"
            with lock:
                state["radios"] = radios
            self._send(200, '{"ok":true}')
            return
        if path == "/api/sound":
            with lock:
                state["sound"] = bool(body.get("on"))
            save_prefs()
            self._send(200, '{"ok":true}')
            return
        if path == "/api/flash/ack":
            nid = body.get("nid")
            with lock:
                flash = state.get("flash")
                if flash and (nid in (None, "") or flash.get("nid") == nid):
                    state["flash"] = None
            self._send(200, '{"ok":true}')
            return
        if path == "/api/log/clear":
            with lock:
                state["diary"] = []
                dest = net_folder(state.get("net_ssid") or "") / "diary.json"
            try:
                dest.write_text("[]", encoding="utf-8")
            except OSError:
                pass
            self._send(200, '{"ok":true}')
            return
        self._send(404, '{"ok":false}')


def prime():
    load_net_names()
    load_remote()
    try:
        load_push()
    except Exception:
        pass
    sound, alerts = load_prefs()
    with lock:
        already = bool(state.get("net_ssid"))
        state["sound"] = sound
        state["alerts_on"] = alerts
        state["scanning_aps"] = True
        if not already:
            state["diary"] = []
            state["book"] = {}
            state["boot_memory"] = set()
            state["memory_ready"] = False
    refresh_radio()
    with lock:
        ssid = state["ssid"]
        rssi = state["rssi"]
        if ssid:
            state["aps"] = [
                {
                    "ssid": ssid,
                    "rssi": rssi if rssi is not None else -60,
                    "open": False,
                    "auth": "",
                    "connected": True,
                    "saved": True,
                }
            ]
    refresh_aps()
    if already:
        return
    if ssid:
        switch_network(ssid)
        start_watching()


def main():
    probe_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        probe_sock.bind(("127.0.0.1", PORT))
    except OSError:
        webbrowser.open(f"http://127.0.0.1:{PORT}/")
        return
    probe_sock.close()
    threading.Thread(target=prime, daemon=True).start()
    threading.Thread(target=watcher, daemon=True).start()
    threading.Thread(target=remote_loop, daemon=True).start()
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    webbrowser.open(f"http://127.0.0.1:{PORT}/")
    print(f"META RADAR PRESENCE live  http://127.0.0.1:{PORT}/", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
