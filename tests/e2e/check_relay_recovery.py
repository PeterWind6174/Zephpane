"""Exercise delay, loss, a bounded stall or a blackout on loopback TURN.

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


def exercise(peer, port, secret, permanent, preview=False, stall=False):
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
        scenario = ("--turn-stall" if stall else "--turn-preview" if preview
                    else "--turn-timeout" if permanent else "--turn-recovery")
        # Both sides use the proxy. Four 16 ms legs give a nominal 64 ms
        # RTT. Log the observed RTP value rather than assuming exact timing.
        hop = .016 if preview or stall else .020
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
        dropped = lost = total = stalled = 0
        finished = False
        while not finished:
            now = time.monotonic()
            if now - start > 82:
                raise RuntimeError("no terminal evidence")
            offline = blackout and now >= blackout and (restore is None or now < restore)
            # In a Wi-Fi stall every original datagram can arrive late.
            # Hold both directions in order, then release the backlog once.
            while pending and pending[0][0] <= now and not (stall and offline):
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
                        if stall:
                            restore = blackout + 3.55
                    if interrupted is None and b"interrupted=" in output:
                        interrupted = now
                        if not permanent and not stall:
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
                if offline and not stall:
                    dropped += 1
                elif not stall and blackout and now < blackout and total % 31 == 0:
                    lost += 1
                else:
                    if offline and stall:
                        stalled += 1
                    # The 3.55 s stall retains all RTP and control traffic,
                    # including retransmissions. Keep a separate hard cap.
                    if len(pending) >= (2048 if stall else 512):
                        raise RuntimeError("fixture overflow")
                    pending.append((now + hop, target, data, address))
        elapsed = time.monotonic()
        lines = output.decode().splitlines()
        if preview:
            if (child.wait(timeout=3) or total <= 0 or dropped or lost or
                    not lines or lines[-1] != "preview=closed" or
                    not any(s.startswith("preview=relay/udp ") for s in lines) or
                    not any(s.startswith("preview=vp8 native_after_drop_ms=") for s in lines)):
                raise RuntimeError(f"missing preview recovery or route {lines}")
            print(scenario, f"nominal_rtt_ms={round(4000 * hop)}", *lines, flush=True)
            return
        if stall:
            if (child.wait(timeout=3) or not stalled or dropped or lost or
                    restore is None or elapsed <= restore or
                    not any(s.startswith("pulse=restored ") and "old_version=blocked" in s
                            for s in lines) or
                    lines[-1] != "route=relay/udp,relay/udp video=192x108 digest=green dtls_ack=ok"):
                raise RuntimeError(f"incomplete stall or recovery {lines}")
            print(scenario, f"stalled={stalled}", f"after_release_ms={round(1000*(elapsed-restore))}",
                  *lines, flush=True)
            return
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
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--preview", action="store_true",
                      help="run the 1440p VP8 native redraw over a delayed loopback relay")
    mode.add_argument("--stall", action="store_true",
                      help="delay a burst by 3.55 s without dropping UDP packets")
    args = parser.parse_args()
    peer = pathlib.Path(args.relay_test).resolve(strict=True)
    with relay(args.turnserver) as (port, secret):
        if args.preview or args.stall:
            return exercise(peer, port, secret, False, preview=args.preview, stall=args.stall)
        for permanent in (False, True):
            exercise(peer, port, secret, permanent)


if __name__ == "__main__":
    main()
