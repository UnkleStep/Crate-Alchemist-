# Crate Alchemist web app (rack)

`crate-alchemist.html` is the whole app in one file. Open it in Chrome or Edge
straight from disk. Nothing is uploaded.

Edit the parts in `src/`, then run `python3 build.py` to rebuild the page.

- `src/00-shell.html`, `src/app.css`: the page and its look.
- `src/01-track-reader.js`, `src/02-sample-analysis.js`: analysis and
  stretch/pitch engines (unchanged from the earlier page).
- `src/03-library.js`: scanning, saved analysis, typed search, saved packs.
- `src/04-rack.js`: slot cards, picking, the shared transport clock, live
  ON/OFF, your track in sync, saved sets, export.

## How playback stays in sync

Every part loops a whole number of bars and is started at its place on one
clock, so parts of different lengths, your track, and anything swapped in
later stay locked together. ON/OFF and solo only move a gain, on the next
beat, the next bar, or straight away (the "Switch on" setting). A reroll
renders the new sound, then swaps it in on the next bar. A tempo change keeps
your bar and beat.
