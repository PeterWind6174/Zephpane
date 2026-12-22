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
    with loopback_forward(exe, origin, turn):
        yield [*SSH, "win", "& './" + exe + "' host"]


@contextlib.contextmanager
def loopback_forward(exe, origin, turn=None):
    if not re.fullmatch(r"(?:[A-Za-z0-9_-]+/)+(?:service_test|win_workspace_test)\.exe", exe):
        raise ValueError("expected a dedicated Windows fixture")
    info = urllib.parse.urlsplit(origin)
    if not info.port or origin not in (f"http://127.0.0.1:{info.port}", f"https://127.0.0.1:{info.port}"):
        raise ValueError("loopback test instance required")
    opts = []
    ports = [info.port] if turn is None else [info.port, turn]
    for port in ports:
        if type(port) is not int or not 1024 <= port <= 65535:
            raise ValueError("unexpected loopback port")
        opts.extend(["-R", f"127.0.0.1:{port}:127.0.0.1:{port}"])
    # Check actual listen addresses before sending the generated test login.
    check = (
        "$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"
        f"$ports=@({','.join(map(str, ports))});"
        "$bound=@(Get-NetTCPConnection -State Listen -LocalPort $ports);"
        "if($bound.Count -ne $ports.Count -or @($bound|Where-Object {$_.LocalAddress -ne '127.0.0.1'}).Count){exit 3};"
        f"if(!(Test-Path -LiteralPath '{exe}' -PathType Leaf)){{exit 4}};"
        "[Console]::WriteLine('loopback');[void][Console]::ReadLine()")
    with subprocess.Popen([*SSH, *opts, "win", check], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, bufsize=0) as tunnel:
        try:
            if (not select.select([tunnel.stdout], [], [], 20)[0] or
                    tunnel.stdout.readline().strip() != b"loopback"):
                raise RuntimeError("could not establish private loopback forwards")
            print(f"Windows test listeners restricted to loopback ({len(ports)})", flush=True)
            yield
        finally:
            tunnel.stdin.close()
            try:
                tunnel.wait(5)
            except subprocess.TimeoutExpired:
                tunnel.terminate()
                tunnel.wait(5)
