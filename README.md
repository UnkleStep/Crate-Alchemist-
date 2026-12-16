# Crate Alchemist Listen (VST3)

Listen matching from the Crate Alchemist web app, inside your DAW. Put it on
your master (or a group), press **Listen** while your track plays, and it
lines up Drums, Bass, Keys and Extra picks from your own packs that fit the
track's key, tempo and feel. The picks play in time with your project, each
with ON and a fader, and you drag any pick straight out as a WAV.

## Where this stands

| Part | State |
| --- | --- |
| Matching core in C++ (track reader, scoring, tempo and pitch render) | Built and tested here: same ranked picks as the web app on 38 of 38 test picks, same reading on 29 of 29 tracks |
| Plugin (window, Listen capture, in-time playback, drag-out, saved state) | Written, not compiled yet. Its first compile is the GitHub build below |
| Windows build | Set up as a GitHub Actions workflow, not run yet |
| In Maschine 3 or any DAW | Not tested yet |

## How you'd use it

1. In the web app, load your packs and press **Save index file**. That saves
   `crate-alchemist-index.json` with every sound's key, tempo, type and feel.
2. In the plugin, press **Index file...** and pick that file, then
   **Samples folder...** and pick the folder that holds your packs (the same
   one you load in the web app).
3. Press play in your DAW and press **Listen**. After 4, 8 or 16 bars it shows
   what it heard and fills the five rows.
4. Turn picks ON and OFF while the track plays (the button or a click on the
   card's waveform). The change lands on the next beat, the next bar, or
   straight away, set by **Switch on**. Solo, pan and volume work the same
   way. **Reroll** swaps a pick for the next best one, still in time;
   **Reroll all** does every card that isn't locked.
5. Drag the **Drag** handle onto a Maschine pad or a track, or press
   **Save all...** to write every pick as a 44.1 kHz, 24-bit WAV.

The plugin remembers the index file, the folder, what it heard and your picks
inside your Maschine project.

## Hosts

- **Maschine 3 (Windows):** loads it as a VST3 effect. Put it on the master or
  a group. It passes your audio through untouched and adds the picks on top.
- **Reason Rack Plugin:** the Rack Plugin can't load other VST3 plugins inside
  it. So in Maschine, put Crate Alchemist Listen on the master beside the Rack
  Plugin and it hears everything, Reason devices included. Reason 12.5 or later
  on its own (not the free Rack Plugin) can load VST3s directly.
- **Pro Tools Intro:** needs the AAX format. That takes Avid's developer kit
  and a code-signing step, so it's a later phase.

## Installing on Windows (once a build exists)

1. On the GitHub run's page, download **CrateAlchemistListen-VST3-Windows**
   and unzip it.
2. Copy the `Crate Alchemist Listen.vst3` folder into
   `C:\Program Files\Common Files\VST3` (Windows asks for admin approval).
3. If Windows blocks it, right-click the file inside the `.vst3` folder,
   choose **Properties**, tick **Unblock**. The build isn't code-signed.
4. In Maschine: **Preferences > Plug-ins > Manager**, then **Rescan**.

There's also a standalone app in the build artifacts, handy for a quick check
outside Maschine. It plays picks at its own 120 BPM clock.

## Building it yourself

```
cmake -S . -B build -A x64 -DCA_BUILD_PLUGIN=ON
cmake --build build --config Release
```

This downloads JUCE 8.0.15. Without `-DCA_BUILD_PLUGIN=ON` it builds only the
matching core and its tests, which need nothing else.

## Licences

JUCE is free under its Starter licence for projects earning under $20k a
year, or under AGPLv3. The VST3 SDK is MIT-licensed. Nothing here copies
Upcycle's or Loopcloud's code, names or look.

## Files

- `core/`: the matching core, plain C++17, no dependencies.
- `tests/`: core tests, plus fixtures exported from the web app.
- `plugin/Source/`: the JUCE plugin.
- `web/`: the web app (slot-card rack). `web/crate-alchemist.html` is the
  whole app in one file; see `web/README.md`.
- `.github/workflows/build-windows.yml`: the Windows build.
- `PLAN.md`: phases and what's next.
