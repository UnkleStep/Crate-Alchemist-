#!/usr/bin/env python3
"""Builds web/crate-alchemist.html from web/src (one file you can open straight from disk)."""
import pathlib
here = pathlib.Path(__file__).resolve().parent
src = here / "src"
shell = (src / "00-shell.html").read_text()
css = (src / "app.css").read_text()
js = "\n".join((src / n).read_text() for n in sorted(p.name for p in src.glob("*.js")))
out = shell.replace("/*__CSS__*/", css).replace("/*__JS__*/", js)
(here / "crate-alchemist.html").write_text(out)
print(f"wrote {here / 'crate-alchemist.html'} ({len(out):,} bytes)")
