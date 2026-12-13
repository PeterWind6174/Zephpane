"""One opt-in Windows test companion. No permanent device or service.

Both the local controller and the authenticated coturn test listener bind
only to 127.0.0.1. Relay tests exercise real TURN/TCP over an SSH forward.
Direct tests send media between the native peers, outside that forward.
"""
import contextlib
import re
import select
import subprocess
import urllib.parse


SSH = ["ssh", "-T", "-oBatchMode=yes", "-oStrictHostKeyChecking=yes",
       "-oUpdateHostKeys=no", "-oForwardAgent=no", "-oForwardX11=no",
       "-oConnectTimeout=10", "-oServerAliveInterval=10",
       "-oExitOnForwardFailure=yes", "-oLogLevel=ERROR"]


@contextlib.contextmanager
def windows_peer(exe, origin, turn):
    # The Windows role is always the dedicated synthetic service_test binary.
    if not re.fullmatch(r"(?:[A-Za-z0-9_-]+/)+service_test\.exe", exe):
        raise ValueError("expected an SSH-home-relative path to service_test.exe")
    info = urllib.parse.urlsplit(origin)
    if info.scheme != "http" or info.hostname != "127.0.0.1" or not info.port:
        raise ValueError("loopback test instance required")
    opts = []
    for port in [info.port, turn]:
        if not 1024 <= port <= 65535:
            raise ValueError("unexpected loopback port")
        opts.extend(["-R", f"127.0.0.1:{port}:127.0.0.1:{port}"])
    # Check actual listen addresses before sending the generated test login.
    check = (
        "$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"
        f"$ports=@({info.port},{turn});"
        "$bound=@(Get-NetTCPConnection -State Listen -LocalPort $ports);"
        "if($bound.Count -ne 2 -or @($bound|Where-Object {$_.LocalAddress -ne '127.0.0.1'}).Count){exit 3};"
        f"if(!(Test-Path -LiteralPath '{exe}' -PathType Leaf)){{exit 4}};"
        "[Console]::WriteLine('loopback');[void][Console]::ReadLine()")
    with subprocess.Popen([*SSH, *opts, "win", check], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, bufsize=0) as tunnel:
        try:
            if (not select.select([tunnel.stdout], [], [], 20)[0] or
                    tunnel.stdout.readline().strip() != b"loopback"):
                raise RuntimeError("could not establish private loopback forwards")
            print("Windows test control and TURN/TCP listeners restricted to loopback", flush=True)
            yield [*SSH, "win", "& './" + exe + "' host"]
        finally:
            tunnel.stdin.close()
            try:
                tunnel.wait(5)
            except subprocess.TimeoutExpired:
                tunnel.terminate()
                tunnel.wait(5)
