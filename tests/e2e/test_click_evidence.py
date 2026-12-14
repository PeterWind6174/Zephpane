"""Match dialog movement, first clicks, native notifications and focus ownership."""

import unittest

from check_trial import check


def fixture():
    mac = ['ICE "host/udp 10.0.0.1:41 -> 10.0.0.2:42"']
    host = ['ICE host/udp 10.0.0.2:42 -> 10.0.0.1:41', 'consent=pending',
            'peer=verified', 'grants=15', 'consent=approved']
    probe = ['click_probe=ready']
    op = 0

    def publish(src):
        host.append(f"source={src} track={src + 10} geometry=2 rect=0,0,400,320 dpi=96")

    def send(action, src, gesture=0, blocked_by=None):
        nonlocal op
        op += 1
        ok = blocked_by is None
        target = src if ok else blocked_by
        host.append(f"op={op} source={src} geom=2 action={action} "
                    f"ok={int(ok)} target={target} epoch=93")
        if action != "move":
            mac.append(f'op {op} "{action}" {str(ok).lower()} source {src} '
                       f'target {target if action == "activate" else 0} gesture {gesture}')
        if action == "activate":
            mac.append(f"confirmed_activation op={op} id={src} key=1 active=1")

    def tap(src, gesture, name):
        drag = name == "caption"
        for edge in ("down", "up"):
            if drag and edge == "up":
                send("move", src, gesture)
            fields = (f"edge={edge} epoch=93 source={src} track={src + 10} "
                      f"geometry=2 version=1 gesture={gesture}")
            stages = ["event", "dispatch", "sent", "received", "caption" if drag else "queued", "ack"]
            if drag and edge == "down":
                stages.append("local-moved")
            if not drag and edge == "up":
                stages.append("same-child")
            for i, stage in enumerate(stages):
                dest = host if stage in ("received", "caption", "queued", "same-child") else mac
                ref = 0 if stage in ("event", "dispatch", "local-moved") else op + 1
                dest.append(f"pointer_trace={stage} {fields} op={ref} us={op * 100 + i}")
            send(edge, src, gesture)
        mac.append(f'click-probe "{name}" paired {gesture}')

    publish(1)
    publish(2)
    send("mode", 0)
    send("activate", 1)
    send("text", 1)
    for i, name in enumerate(("cancel", "save", "discard")):
        if i == 1:
            send("activate", 2)
            send("activate", 1)
        if i == 2:
            tap(1, 7, "caption")
        tap(1, (2, 5, 8)[i], "tab")
        publish(3 + i)
        send("followFocus", 3 + i)
        send("followFocus", 1, blocked_by=3 + i)
        tap(3 + i, 2, name)
        send("followFocus", 1)
    for n, control in enumerate((1, 2, 1, 3, 1, 4), 1):
        for step in range(3):
            probe.append(f"click_probe=edge control={control} step={step} ordinal={n} tick={10*n+step}")
    probe.append("click_probe=pass actions=6")
    host.append("stop=viewer-quit")
    mac.extend(["PASS   : ViewerTests::livePreparation()", "3 passed, 0 failed, 0 skipped"])
    return ["\n".join(rows) for rows in (mac, host, probe)]


class DialogEvidence(unittest.TestCase):
    def test_six_clicks_one_move(self):
        result = check(*fixture(), "clicks")
        self.assertEqual((result["clicks"], result["local_drags"], result["owner_refusals"],
                          result["host_activations"], result["mac_key_observed"]), (6, 1, 3, 3, 3))
        # 3 setup, 3 x 7 for dialogs, 2 activations and 2 drag edges. The
        # successful move between the two edges is only logged by the host.
        self.assertEqual((result["operations"], result["host_moves"]), (28, 1))

    def test_mismatches(self):
        for side, before, after in [
            (0, '"cancel" paired 2', '"discard" paired 2'),
            (0, '"save" paired 2', '"save" paired 3'),
            (0, 'key=1 active=1', 'key=0 active=1'),
            (0, '"down" true source 1 target 0 gesture 2', '"down" true source 1 target 0 gesture 3'),
            (0, '"followFocus" false', '"followFocus" true'),
            (1, "grants=15", "grants=127"),
            (1, "grants=15", "grants=15\nsource=1 track=11 geometry=2 "),
            (1, "stop=viewer-quit", "stop=viewer-quit\nsource=1 track=11 geometry=2 "),
            (1, "action=down ok=1 target=1", "action=down ok=1 target=3"),
            (1, "action=followFocus ok=0 target=3", "action=followFocus ok=0 target=4"),
            (1, "action=followFocus ok=1 target=3", "action=followFocus ok=1 target=1"),
            (1, "geom=2 action=followFocus", "geom=3 action=followFocus"),
            (1, "source=3 track=13 geometry=2 rect=", "source=3 track=14 geometry=2 rect="),
            (1, "action=move ok=1", "action=move ok=0"),
            (1, "action=move ok=1 target=1", "action=move ok=1 target=3"),
            (1, "target=1 epoch=93", "target=1 epoch=94"),
            (1, "stop=viewer-quit", "input-version=2\nstop=viewer-quit"),
            (1, "stop=viewer-quit", "stop=error"),
            (2, "control=1 step=0", "control=1 step=1"),
            (2, "control=2", "control=3"),
            (2, "pass actions=6", "pass actions=7"),
        ]:
            logs = fixture()
            self.assertIn(before, logs[side])
            logs[side] = logs[side].replace(before, after, 1)
            with self.subTest(side=side, mutation=after), self.assertRaises(ValueError):
                check(*logs, "clicks")


if __name__ == "__main__":
    unittest.main()
