"""Read-only MCP checks for a running, explicitly authorized Zephpane QA session.

Pass the executable and ticket path from the client card. Never read or log the
ticket. The host must allow Calculator and optionally the separate UIA fixtures.
No personal windows, UI values or image files are printed or persisted.
"""
import argparse
import base64
import json
from pathlib import Path
import selectors
import struct
import subprocess
import sys


def check(condition, description):
    if not condition:
        raise ValueError(description)


class Client:
    def __init__(self, binary, ticket):
        self.process = subprocess.Popen(
            [binary, "--mcp", ticket], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        )
        self.sequence = 0
        self.images = []

    def close(self):
        self.process.stdin.close()
        try:
            self.process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise ValueError("stdio client failed to exit")
        finally:
            self.process.stdout.close()

    def rpc(self, method, params=None, notice=False):
        self.sequence += 1
        request = {"jsonrpc": "2.0", "method": method, "params": params or {}}
        if not notice:
            request["id"] = self.sequence
        self.process.stdin.write(json.dumps(request).encode() + b"\n")
        self.process.stdin.flush()
        if notice:
            return
        with selectors.DefaultSelector() as sel:
            sel.register(self.process.stdout, selectors.EVENT_READ)
            check(sel.select(28), "MCP timeout")
        line = self.process.stdout.readline(14 * 1024 * 1024)
        check(line.endswith(b"\n"), "closed or truncated stdio")
        value = json.loads(line)
        check(value.get("id") == self.sequence and "result" in value, "RPC failed")
        return value["result"]

    def start(self):
        version = "2025-11-25"
        reply = self.rpc("initialize", {
            "protocolVersion": version, "capabilities": {},
            "clientInfo": {"name": "Zephpane QA", "version": "1"},
        })
        check(reply["protocolVersion"] == version, "protocol version")
        self.rpc("notifications/initialized", notice=True)
        self.rpc("ping")
        names = {t["name"] for t in self.rpc("tools/list")["tools"]}
        check("zephpane_windows" in names and "zephpane_controls" in names,
              "missing approved reads")
        print("tools", len(names), "capture", "zephpane_capture" in names,
              "input", "zephpane_action" in names)
        return names

    def call(self, name, target=None, expect=True, **options):
        reply = self.rpc("tools/call", {"name": "zephpane_" + name,
                                         "arguments": {**(target or {}), **options}})
        items = reply["content"]
        check(items and items[0]["type"] == "text", "missing response body")
        value = json.loads(items[0]["text"])
        check("SuppressedTestMarker" not in items[0]["text"], "masked field exposed")
        self.images = []
        for item in items[1:]:
            check(item["type"] == "image" and item["mimeType"] == "image/png",
                  "unexpected image type")
            data = base64.b64decode(item["data"], validate=True)
            check(data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR",
                  "invalid PNG header")
            self.images.append(struct.unpack(">II", data[16:24]))
        if not value.get("ok"):
            check(not self.images, "image returned with denial")
            error = value.get("error", "")
            check(len(error) < 70 and error.replace("-", "").isalnum(), "unsafe error")
            print("denied", name, error)
        check(value.get("ok") is expect, "unexpected " + name + " result")
        return value


def target(row):
    return {k: row[k] for k in ("epoch", "id", "geometry")}


def verify(client, mode):
    tools = client.start()
    if mode == "paused":
        result = client.call("windows", expect=False)
        check(result["error"] == "denied-or-paused", "paused result")
        return
    first = client.call("windows")
    windows = first["windows"]
    labels = {"计算器": "calc", "Calculator": "calc",
              "Zephpane UIA synthetic clear": "clear",
              "Zephpane UIA synthetic masked": "masked"}
    check(all(row["title"] in labels for row in windows), "unapproved window in list")
    items = {labels[row["title"]]: target(row) for row in windows}
    check(len(items) == len(windows) and "calc" in items, "wrong window scope")
    print("scope", sorted(items))
    if mode == "limited":
        check(len(windows) == 1 and "zephpane_action" not in tools
              and "zephpane_capture" not in tools, "client not restricted")
    calc = items["calc"]
    filtered = client.call("windows", ids=[calc["id"]])["windows"]
    check(len(filtered) == 1 and target(filtered[0]) == calc, "ID filter")
    app = filtered[0]["app"]
    selected = client.call("windows", app=app)["windows"]
    check(app and len(selected) == 1 and target(selected[0]) == calc, "app filter")
    check(not client.call("windows", app="nonexistent-Zephpane-1213")["windows"],
          "nonexistent app")
    tree = client.call("controls", calc, action="tree", depth=16, limit=200)
    nodes = tree["nodes"]
    check("zephpane_action" not in tools, "expected read-only QA configuration")
    check(any(v.get("automationId") == "num7Button" for v in nodes), "calculator button")
    check(all(not v.get("actions") for v in nodes), "read-only tree included actions")
    node = client.call("controls", calc, action="find", automationId="num7Button",
                       depth=16, limit=200)["nodes"]
    check(len(node) == 1 and node[0]["role"] == "Button", "lookup")
    current = client.call("controls", calc, action="state", element=node[0]["element"])
    check(current["node"]["automationId"] == "num7Button", "state mismatch")
    check(not node[0].get("actions") and not current["node"].get("actions"),
          "read-only lookup included actions")
    print("calculator nodes", len(nodes), "find/state read-only OK")
    stale = {**calc, "geometry": calc["geometry"] + 1}
    rejected = client.call("controls", stale, expect=False, action="tree")
    check(rejected["error"] == "denied-or-stale-window", "old geometry")
    if "zephpane_capture" in tools:
        result = client.call("capture", calc, expect=False)
        check(result["error"] in {"denied", "capture-protected-or-uncertain",
                                  "denied-or-stale-window"}, "shared frame")
    if mode != "fixtures":
        return
    check(set(items) == {"calc", "clear", "masked"}, "missing test fixture")
    clear, masked = items["clear"], items["masked"]
    group = client.call("inspect_many", targets=[clear, masked])["items"]
    check(len(group) == 2 and all(i["ok"] for i in group), "tree batch")
    check(all(not n.get("actions") for i in group for n in i["nodes"]),
          "batch included actions")
    button = next(v for v in group[0]["nodes"] if v.get("name") == "Synthetic Invoke")
    result = client.call("capture", clear)
    full = (result["width"], result["height"])
    check(client.images == [full] and full[0] > 300 and full[1] > 250, "full window")
    client.call("capture", clear, region={"x": 20, "y": 140, "width": 92, "height": 32})
    check(client.images == [(92, 32)], "region dimensions")
    client.call("capture", clear, element=button["element"])
    check(len(client.images) == 1 and 0 < client.images[0][0] < full[0], "element")
    print("PNG window", full, "region 92x32", "element", client.images[0])
    result = client.call("capture", masked, expect=False)
    check(result["error"] == "capture-protected-or-uncertain", "masked capture")
    mixed = client.call("capture_many", targets=[masked, clear, calc])["items"]
    check([v["ok"] for v in mixed] == [False, True, False] and
          mixed[1]["imageIndex"] == 0 and client.images == [full], "mixed batch")
    print("mixed image batch protected/clear/framed OK")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("ticket", type=Path)
    parser.add_argument("mode", choices=["read", "fixtures", "limited", "paused", "revoked"])
    args = parser.parse_args()
    check(args.executable.is_file() and args.executable.name == "Zephpane",
          "expected packaged viewer")
    if args.mode == "revoked":
        check(not args.ticket.exists(), "ticket persisted after revoke")
        proc = subprocess.run([args.executable, "--mcp", args.ticket], input=b"",
                              capture_output=True, timeout=5)
        check(proc.returncode == 3 and not proc.stdout, "revoked configuration accepted")
    else:
        client = Client(args.executable, args.ticket)
        try:
            verify(client, args.mode)
        finally:
            client.close()
        check(client.process.returncode == 0, "stdio exit status")
    print("PASS", args.mode)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration, subprocess.TimeoutExpired) as err:
        print("FAIL", str(err) if type(err) is ValueError else type(err).__name__)
        sys.exit(1)
