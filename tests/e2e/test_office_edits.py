"""Office readback evidence must belong to the exact sample and action stream."""
from pathlib import Path
import tempfile
import unittest

from check_office_edits import SUFFIXES, create, filename, trace, verify_file


TOKEN = "a1b2c3d4e5f60718"


def logs():
    mac = ['ICE "host/udp 10.0.0.1:41 -> 10.0.0.2:42"']
    host = ["consent=pending", "peer=verified", "grants=15", "consent=approved",
            "ICE host/udp 10.0.0.2:42 -> 10.0.0.1:41"]
    pos = 0
    for n, app in enumerate(SUFFIXES, 1):
        first = pos + 1
        keys = {"Excel": "tkk", "PPT": "kkkk"}.get(app, "kkkkt")
        for command in "a" + keys + "kkkk":
            action = dict(k="key", a="activate", t="text")[command]
            pos += 1
            mac.append(f'op {pos} "{action}" true source {n} target {n if command == "a" else 0}')
            host.append(f"op={pos} source={n} geom=2 action={action} ok=1 target={n}")
        mac.append(f"office-saved {app} {TOKEN} id {n} first {first} last {pos}")
    return ("\n".join(mac + ["PASS   : ViewerTests::livePreparation()"]),
            "\n".join(host + ["stop=viewer-quit"]))


class OfficeChecks(unittest.TestCase):
    def test_pairing_and_order(self):
        mac, host = logs()
        result = trace(mac, host, TOKEN)
        self.assertEqual(result["operations"], 57)
        self.assertEqual(result["host_activations"], 6)
        for viewer, peer in (
            (mac.replace("office-saved Code", "office-saved VS"), host),
            (mac.replace(TOKEN, "0" * 16), host),
            (mac.replace("first 1 ", "first 2 "), host),
            (mac, host.replace("ok=1", "ok=0", 1)),
            (mac, host.replace("action=key ok=1 target=1", "action=key ok=1 target=2", 1)),
            (mac, host.replace("grants=15", "grants=31")),
            (mac + "\nviewer input waiting for link true", host),
        ):
            with self.assertRaises(ValueError):
                trace(viewer, peer, TOKEN)

    def test_text_readback(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / filename("Code", TOKEN)
            expected = f"// QA {TOKEN} ZP{TOKEN}OK"
            path.write_text(expected, encoding="utf-8-sig")
            verify_file(root, "Code", TOKEN)
            for bad in (expected + "s", expected[:-1], expected + expected):
                path.write_text(bad, encoding="utf-8")
                with self.assertRaises(ValueError):
                    verify_file(root, "Code", TOKEN)
        for bad in ("../personal", "ABC", "0" * 17):
            with self.assertRaises(ValueError):
                filename("Code", bad)

    def test_fresh_samples(self):
        try:
            import docx
            import openpyxl
            import pptx
        except ImportError:
            self.skipTest("sample generator requires python-docx, openpyxl and python-pptx")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "samples"
            token = create(root)
            with self.assertRaises(FileExistsError):
                create(root)
            for app in SUFFIXES:
                with self.assertRaises(ValueError, msg=f"unchanged {app}"):
                    verify_file(root, app, token)
            marker = f"ZP{token}OK"
            for app in ("Note", "Code", "VS"):
                with (root / filename(app, token)).open("a", encoding="utf-8") as stream:
                    stream.write(marker)
            word = root / filename("Word", token)
            document = docx.Document(word)
            document.paragraphs[0].add_run(marker)
            document.save(word)
            excel = root / filename("Excel", token)
            book = openpyxl.load_workbook(excel)
            self.assertEqual(book.active.sheet_view.selection[0].activeCell, "C5")
            book.active["C5"] = marker
            book.save(excel)
            slides = root / filename("PPT", token)
            presentation = pptx.Presentation(slides)
            presentation.slides.add_slide(presentation.slide_layouts[1])
            presentation.save(slides)
            for app in SUFFIXES:
                verify_file(root, app, token)
            document.paragraphs[0].add_run(marker)
            document.save(word)
            book.active["A1"] = marker
            book.save(excel)
            presentation.slides.add_slide(presentation.slide_layouts[1])
            presentation.save(slides)
            for app in ("Word", "Excel", "PPT"):
                with self.assertRaises(ValueError, msg=f"malformed {app}"):
                    verify_file(root, app, token)
