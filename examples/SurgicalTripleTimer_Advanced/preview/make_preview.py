#!/usr/bin/env python3
"""Builds the offline preview of the web panel from ../data.

preview.html             reads ../data live: edit a file, reload the page
preview-standalone.html  one self-contained file (phone, e-mail); re-run after edits

Run again after changing index.html.
"""
import base64
import pathlib
import re

here = pathlib.Path(__file__).resolve().parent
data = here.parent / "data"
index = (data / "index.html").read_text(encoding="utf-8")
index = re.sub(r"<title>.*?</title>", "<title>Preview: Surgical Triple Timer</title>", index, count=1, flags=re.S)
MOCKS = ["mock.js", "preview_mock.js"]

live = index.replace("<head>", '<head>\n<base href="../data/">', 1)
tags = "".join(f'<script src="../preview/{m}"></script>\n' for m in MOCKS)
live = live.replace('<script src="qr.js"></script>', tags + '<script src="qr.js"></script>', 1)
(here / "preview.html").write_text(live, encoding="utf-8")


def script(path):
    return "<script>\n" + path.read_text(encoding="utf-8").replace("</script", "<\\/script") + "\n</script>"


one = index.replace('<script src="qr.js"></script>', "".join(script(here / m) + "\n" for m in MOCKS) + '<script src="qr.js"></script>', 1)
one = re.sub(r'<script src="([^"]+)"></script>', lambda m: script(data / m.group(1)), one)
one = one.replace('<link rel="stylesheet" href="style.css">',
                  "<style>\n" + (data / "style.css").read_text(encoding="utf-8") + "\n</style>")
for image in data.glob("*.png"):
    uri = "data:image/png;base64," + base64.b64encode(image.read_bytes()).decode()
    one = re.sub(r"""(["'(])""" + re.escape(image.name) + r"""(["')])""", lambda m: m.group(1) + uri + m.group(2), one)
(here / "preview-standalone.html").write_text(one, encoding="utf-8")
print("preview.html and preview-standalone.html written")
