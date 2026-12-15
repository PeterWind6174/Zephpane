"""Read-only check of a known Zephpane HTTPS service, without signing in.

Pass a trusted server link as a local text file. No redirects, proxy, tokens,
cookies, login requests or changes to the server. Never print the endpoint
or any response text. This checks the public control plane, not TURN or ICE.
"""
import argparse
import base64
import datetime
import http.client
import json
from pathlib import Path
import re
import ssl
import sys
import time
from urllib.parse import quote, unquote, urlsplit


class CheckFailed(Exception):
    """Only static, user-safe errors may be printed."""


def profile(text):
    matched = re.fullmatch(
        r"zephpane://server\?v=1&origin=([A-Za-z0-9%._~-]+)&pin=([A-Za-z0-9_-]{43})"
        r"&mode=(auto|direct|relay)&node=([A-Za-z0-9_-]{0,32})", text.strip())
    if not matched:
        raise CheckFailed("Invalid public server link")
    encoded, key, mode, node = matched.groups()
    decoded = base64.urlsafe_b64decode(key + "=")
    if (base64.urlsafe_b64encode(decoded).decode("ascii").rstrip("=") != key
            or (mode == "relay" and not node) or (mode == "direct" and node)):
        raise CheckFailed("Invalid key or route settings")
    origin = unquote(encoded)
    try:
        url = urlsplit(origin)
        port = url.port
        hostname = url.hostname
    except ValueError:
        raise CheckFailed("Invalid server origin") from None
    if (len(origin) > 240 or not hostname or not origin.startswith("https://")
            or not re.fullmatch(r"[a-z0-9.:-]+", hostname) or port in (0, 443)
            or quote(origin, safe="") != encoded):
        raise CheckFailed("Expected a canonical HTTPS origin")
    host = f"[{hostname}]" if ":" in hostname else hostname
    if origin != "https://" + host + (f":{port}" if port else ""):
        raise CheckFailed("Unexpected fields in server origin")
    return origin, hostname, port or 443, key


def read_public(conn, path):
    conn.request("GET", path, headers={"Accept": "application/json"})
    response = conn.getresponse()
    if response.status != 200:
        raise CheckFailed(f"Unexpected HTTP status on {path}")
    raw = response.read(32769)
    if len(raw) > 32768:
        raise CheckFailed(f"Oversized response on {path}")
    try:
        value = json.loads(raw.decode("utf-8"))
    except (ValueError, RecursionError):
        raise CheckFailed(f"Invalid JSON on {path}") from None
    if (not isinstance(value, dict) or type(value.get("v")) is not int
            or value["v"] != 1):
        raise CheckFailed(f"Unsupported response on {path}")
    return value


def check(text):
    origin, host, port, pin = profile(text)
    conn = http.client.HTTPSConnection(host, port, timeout=8, context=ssl.create_default_context())
    try:
        start = time.monotonic()
        conn.connect()
        tls = time.monotonic()
        expiry = ssl.cert_time_to_seconds(conn.sock.getpeercert()["notAfter"])
        if read_public(conn, "/healthz").get("ok") is not True:
            raise CheckFailed("Health check failed")
        info = read_public(conn, "/v1/info")
        elapsed = time.monotonic() - start
    finally:
        conn.close()
    if info.get("origin") != origin or info.get("public_key") != pin:
        raise CheckFailed("Instance or signing key mismatch")
    if info.get("setup") is not False:
        raise CheckFailed("Server setup is incomplete")
    if info.get("time_proof") is not True:
        raise CheckFailed("Time proof is unavailable")
    remember = info.get("remember_seconds", 0)
    if type(remember) is not int or not 0 <= remember <= 30 * 86400:
        raise CheckFailed("Unexpected sign-in lifetime")
    expires = datetime.datetime.fromtimestamp(expiry, datetime.timezone.utc)
    return {"tls_until": expires.isoformat(), "connect_tls_ms": round(1000 * (tls - start)),
            "total_ms": round(1000 * elapsed), "health": True, "instance_match": True,
            "maximum_login_days": remember / 86400}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path, help="trusted Zephpane public configuration text")
    args = parser.parse_args()
    try:
        if not args.file.is_file() or args.file.stat().st_size > 1024:
            raise CheckFailed("Expected a small public configuration file")
        with args.file.open("rb") as source:
            result = check(source.read(1025).decode("ascii"))
    except CheckFailed as error:
        print(str(error), file=sys.stderr)
        return 1
    except (OSError, UnicodeError, http.client.HTTPException, ValueError) as error:
        print(f"Public service check failed ({type(error).__name__})", file=sys.stderr)
        return 1
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
