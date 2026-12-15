"""Opt-in editing trial on fresh synthetic Office, text and source files.

'create' is local and never launches applications. 'check' reads only the
named test copies and compares the actions in both endpoint logs. Nothing in
this script opens a personal document or interacts with a running program.
"""
import argparse
import json
from pathlib import Path
import re
import secrets

from check_trial import check_office_grant, check_operations, require
from ice_evidence import trial_routes


SUFFIXES = {"Note": "txt", "Code": "txt", "VS": "cpp", "Word": "docx",
            "Excel": "xlsx", "PPT": "pptx"}


def filename(app, token):
    require(re.fullmatch(r"[a-f0-9]{16}", token) and app in SUFFIXES, "invalid sample ID")
    return f"ZP{app}{token}.{SUFFIXES[app]}"


def create(root):
    import docx
    import openpyxl
    import pptx

    token = secrets.token_hex(8)
    root.mkdir(mode=0o700, exist_ok=False)
    for app in ("Note", "Code", "VS"):
        path = root / filename(app, token)
        path.write_text(f"// QA {token} ", encoding="utf-8-sig")
    letter = docx.Document()
    letter.add_paragraph(f"QA {token} ")
    letter.save(root / filename("Word", token))
    book = openpyxl.Workbook()
    book.active["A1"] = f"QA {token}"
    book.active.sheet_view.selection[0].activeCell = "C5"
    book.active.sheet_view.selection[0].sqref = "C5"
    book.save(root / filename("Excel", token))
    slides = pptx.Presentation()
    page = slides.slides.add_slide(slides.slide_layouts[0])
    page.shapes.title.text = f"QA {token}"
    slides.save(root / filename("PPT", token))
    return token


def verify_file(root, app, token):
    path = root / filename(app, token)
    require(path.is_file() and not path.is_symlink() and 0 < path.stat().st_size < 2**22,
            "unexpected sample file")
    marker = f"ZP{token}OK"
    if app == "PPT":
        import pptx
        slides = pptx.Presentation(path).slides
        require(len(slides) == 2 and slides[0].shapes.title.text == f"QA {token}",
                "inserted slide or original title missing")
    elif app == "Excel":
        import openpyxl
        book = openpyxl.load_workbook(path, read_only=True)
        try:
            require(book.active["A1"].value == f"QA {token}" and
                    book.active["C5"].value == marker, "incorrect saved cell")
        finally:
            book.close()
    elif app == "Word":
        import docx
        content = "\n".join(p.text for p in docx.Document(path).paragraphs)
        require(content.strip() == f"QA {token} {marker}", "incorrect saved paragraph")
    else:
        content = path.read_text(encoding="utf-8-sig").strip()
        require(content == f"// QA {token} {marker}", "unexpected source text")


def trace(mac, host, token):
    require("PASS   : ViewerTests::livePreparation()" in mac and
            "FAIL!" not in mac and "viewer input waiting for link true" not in mac,
            "incomplete or interrupted viewer run")
    check_office_grant(host)
    routes = trial_routes(mac, host)
    info = {"routes": routes}
    events, _ = check_operations(mac, host, "", "office-edits", info)
    # Surface visibility can change on activation and is not user input.
    events = [e for e in events if e[2] != "visibility"]
    rows = re.findall(r"office-saved (\w+) ([a-f0-9]+) id (\d+) first (\d+) last (\d+)", mac)
    require(len(rows) == len(SUFFIXES) and len(set(row[2] for row in rows)) == len(rows),
            "missing or repeated sample window")
    for expected, (app, sample, source, first, last) in zip(SUFFIXES, rows):
        require(app == expected and sample == token and int(source) > 0, "unexpected sample")
        keys = ["key"] * 4
        body = (keys if app == "PPT" else
                ["text", "key", "key"] if app == "Excel" else keys + ["text"])
        actions = ["activate"] + body + keys
        group = [e for e in events if int(first) <= int(e[0]) <= int(last)]
        require([e[2] for e in group] == actions and group[0][0] == first and
                group[-1][0] == last and all(e[1] == e[4] == source and e[3] == "1"
                                             for e in group), f"operation mismatch for {app}")
    inputs = [e for e in events if e[2] in ("activate", "key", "text")]
    require(len(inputs) == 57 and all(e[2] in ("activate", "key", "text", "mode")
                                      and e[3] == "1" for e in events),
            "unexpected remote inputs")
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("create").add_argument("directory", type=Path)
    check = commands.add_parser("check")
    check.add_argument("token")
    for field in ("directory", "viewer", "host"):
        check.add_argument(field, type=Path)
    args = parser.parse_args()
    if args.command == "create":
        print(create(args.directory))
        return
    for app in SUFFIXES:
        verify_file(args.directory, app, args.token)
        print(app, "file readback verified", flush=True)
    print(json.dumps(trace(args.viewer.read_text(encoding="utf-8-sig"),
                           args.host.read_text(encoding="utf-8-sig"), args.token)))


if __name__ == "__main__":
    main()
