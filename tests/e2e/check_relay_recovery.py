"""Inject delay, loss and a blackout into an isolated loopback TURN test.

The proxy and its upstream sockets bind only IPv4 loopback. The test never
modifies system routes, interface state, public servers or firewall rules.
"""

import argparse
import base64
import collections
import contextlib
import hashlib
import hmac
import os
import pathlib
import secrets
import selectors
import socket
import subprocess
import time

from check_relay import relay

LOCAL = "127.0.0.1"


def exercise(peer, port, secret, permanent):
    with contextlib.ExitStack() as stack:
        events = stack.enter_context(selectors.DefaultSelector())

        def endpoint():
            sock = stack.enter_context(socket.socket(type=socket.SOCK_DGRAM))
            sock.bind((LOCAL, 0))
            sock.setblocking(False)
            return sock

        listener = endpoint()
        events.register(listener, selectors.EVENT_READ)
        user = f"{int(time.time()) + 160}:{secrets.token_hex(12)}"
        password = base64.b64encode(
            hmac.digest(secret.encode(), user.encode(), hashlib.sha1)).decode()
        url = f"turn:{LOCAL}:{listener.getsockname()[1]}?transport=udp"
        scenario = "--turn-timeout" if permanent else "--turn-recovery"
        child = stack.enter_context(subprocess.Popen(
            [str(peer), scenario], stdin=subprocess.PIPE, stdout=subprocess.PIPE))
        stack.callback(lambda: child.kill() if child.poll() is None else None)
        child.stdin.write(f"{url}\n{user}\n{password}\n".encode())
        child.stdin.close()
        events.register(child.stdout, selectors.EVENT_READ)
        associations = {}
        pending = collections.deque()
        output = b""
        start = time.monotonic()
        blackout = restore = interrupted = None
        dropped = lost = total = 0
        finished = False
        while not finished:
            now = time.monotonic()
            if now - start > 82:
                raise RuntimeError("no terminal evidence")
            offline = blackout and now >= blackout and (restore is None or now < restore)
            while pending and pending[0][0] <= now:
                _, connection, data, dest = pending.popleft()
                if offline:
                    dropped += 1
                elif connection == listener:
                    connection.sendto(data, dest)
                else:
                    connection.send(data)
            for key, _ in events.select(.004):
                sock = key.fileobj
                if sock == child.stdout:
                    data = os.read(sock.fileno(), 4096)
                    if not data:
                        finished = True
                        break
                    output += data
                    if blackout is None and b"media-ready\n" in output:
                        blackout = now + 2.5
                    if interrupted is None and b"interrupted=" in output:
                        interrupted = now
                        if not permanent:
                            restore = now + .65
                    continue
                data, source = sock.recvfrom(65535)
                # ICE may probe a local listener from a different interface.
                # Never forward those datagrams or allocate sockets for them.
                if source[0] != LOCAL:
                    continue
                if sock == listener:
                    if source not in associations:
                        if len(associations) >= 12:
                            raise RuntimeError("too many test allocations")
                        association = endpoint()
                        association.connect((LOCAL, port))
                        events.register(association, selectors.EVENT_READ, source)
                        associations[source] = association
                    target, address = associations[source], (LOCAL, port)
                else:
                    target, address = listener, key.data
                total += 1
                if offline:
                    dropped += 1
                elif blackout and now < blackout and total % 31 == 0:
                    lost += 1
                else:
                    if len(pending) >= 512:
                        raise RuntimeError("fixture overflow")
                    pending.append((now + .020, target, data, address))
        elapsed = time.monotonic()
        lines = output.decode().splitlines()
        held = sorted(s.split("=")[1] for s in lines if s.startswith("interrupted="))
        resumed = sorted(s.split("=")[1] for s in lines if s.startswith("rejoined="))
        if (child.wait(timeout=3) or not held or not lost or not dropped or
                interrupted is None or blackout is None or interrupted <= blackout):
            raise RuntimeError(f"missing blackout or interrupted event {lines}")
        if elapsed - interrupted > 14:
            raise RuntimeError("exceeded recovery window")
        if permanent:
            if resumed or lines[-1] != "timeout=disconnected":
                raise RuntimeError(f"did not terminate safely {lines}")
        elif (held != resumed or restore is None or not elapsed > restore or
              lines[-1] != "route=relay/udp,relay/udp video=192x108 digest=green dtls_ack=ok"):
            raise RuntimeError(f"missing fresh image or acknowledgement {lines}")
        print(scenario, f"lost={lost} blackout_dropped={dropped}",
              f"detect_ms={round(1000*(interrupted-blackout))}",
              f"after_hold_ms={round(1000*(elapsed-interrupted))}",
              *lines, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("turnserver")
    parser.add_argument("relay_test")
    args = parser.parse_args()
    peer = pathlib.Path(args.relay_test).resolve(strict=True)
    with relay(args.turnserver) as (port, secret):
        for permanent in (False, True):
            exercise(peer, port, secret, permanent)


if __name__ == "__main__":
    main()
