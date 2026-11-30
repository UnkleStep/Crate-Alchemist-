# Plugin plan

## Phase 1: skeleton (this drop)
- Port the web app's track reader, Listen scoring and render path to C++,
  and check them against the web app. Done: 59 of 59 core checks, 38 of 38
  ranked picks identical, 29 of 29 track readings identical.
- JUCE 8 VST3 effect with a standalone app. Written, not compiled.
  - Listen: captures 4, 8 or 16 bars of the incoming audio while the host
    plays, reads key and feel the same way as the web app. Tempo comes from
    the host.
  - Matching: the web app's index file is the library, so analysis is shared
    and nothing is re-analysed in the DAW.
  - Playback: each pick is rendered to the host's tempo and loops from bar 1,
    following the host's beat position, so it comes in on time. ON, faders
    and Next never restart anything.
  - Drag-out: each pick is also rendered as a 44.1 kHz, 24-bit WAV.
  - Bass and Keys re-pitch into the project key, like the web app.
- Windows build on GitHub Actions.

## Phase 2: first real build
- Run the workflow and fix whatever the first compile turns up.
- Try it in Maschine 3 on Windows: loading, Listen, playback timing, drag to
  a pad, saving and reopening a project.

## Phase 3: no index file needed
- Scan pack folders in the plugin itself (the core can already analyse
  audio), with the analysis cached on disk like the web app's.
- Typed search ("warm analog bassline") in the plugin.

## Later
- AAX for Pro Tools: needs an Avid developer account, the AAX SDK and PACE
  signing.
- Code-signing the Windows build so Windows doesn't flag it.
- Move to JUCE 9 once the plugin is settled on 8.
