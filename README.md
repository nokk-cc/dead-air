# DeadAir

*by Nokk Music*

A small Mac/Windows app that removes dead air from podcast and voice recordings. Open a file
and DeadAir finds every pause where there's only room tone, hum or hiss. It shows you what it will
cut, lets you play the edit back, and exports a tightened WAV.

Use it alongside any DAW: export the cleaned file and drop it into Pro Tools, Logic, Reaper and so on.

## Using it

1. **Open** a WAV, AIFF, FLAC or MP3 (or drag it onto the window). DeadAir analyses it and sets the threshold automatically.
2. The **red areas** will be cut. Green is speech, grey is room noise. The orange line is the threshold.
3. Press **Space** with **Edited** selected to hear the result. Click anywhere to jump there.
4. Adjust settings until it sounds right, then click **Export...**

| Control | What it does | Start with |
|---|---|---|
| **Threshold** | Anything quieter than this counts as a pause. Drag the orange line or click **Auto**. Put it between the room noise and your quietest breath. | Auto |
| **Cut pauses longer than** | Shorter gaps (between words, breaths) are never touched. | 500 ms |
| **Keep padding** | Audio kept before and after speech, so breaths and word endings aren't clipped. | 100 ms |
| **Shorten pauses to / Remove completely** | Shortening keeps a natural-sounding gap. Removing leaves only the padding. | Shorten to 350 ms |
| **Ignore blips under** | Clicks, bumps and mouth noises shorter than this don't count as speech. | 40 ms |
| **Hum filter** | Mains hum and rumble below this frequency are ignored when deciding what's speech. Only the decision uses it: **the exported audio is not filtered**. | 120 Hz |
| **Trim start / end** | Also cut the silence before the first and after the last word. | On |
| **Output** | *Cut pauses out* makes a shorter file. *Mute pauses* keeps the length the same, for multitrack sessions where each mic must stay in sync. | Cut |

**Audio Setup...** picks the driver and output: **ASIO** for audio interfaces on Windows (also
Windows Audio and DirectSound), Core Audio on Mac. It also sets the output pair, sample rate and buffer
size, and ASIO drivers get a *Control Panel* button. Your choice is remembered next time.
**Volume** sets the playback level only. It never changes the exported file. Double-click it to reset to 0 dB.

**Double-click a red area** to keep that particular pause (it turns amber). Double-click it again to cut it after all.
Use the mouse wheel to zoom and Shift+wheel to scroll.

Every cut gets a 10 ms equal-power crossfade, so there are no clicks. The audio between cuts
is untouched, sample for sample. Export is a 24-bit WAV at the original sample rate and channel count.
The original file is never modified.

## Building

Requirements: CMake 3.22+, Git, and a C++17 compiler (Visual Studio 2022 Build Tools on Windows, Xcode on macOS).
JUCE is downloaded automatically.

```bash
cmake -B build
cmake --build build --config Release
ctest --test-dir build -C Release      # engine + real-file tests
```

The app is at `build/DeadAir_artefacts/Release/DeadAir.exe` (Windows) or `DeadAir.app` (macOS).

**No Mac?** Push this repo to GitHub. `.github/workflows/build.yml` builds both the Windows and the
macOS (Apple Silicon + Intel) app, runs the tests, and attaches zips to each run.

### Before giving it to other people

* macOS: unsigned apps are blocked by Gatekeeper (users must right-click > Open). Sign and notarize it
  with an Apple Developer account to avoid that.
* Windows: unsigned apps show a SmartScreen warning until the app builds reputation or is code-signed.
* ASIO: the app is built with JUCE's bundled ASIO SDK, which is GPLv3. For a closed-source release,
  get Steinberg's proprietary ASIO licence or build with `JUCE_ASIO=0` (Windows Audio/DirectSound only).
* JUCE licence: JUCE is AGPLv3 or commercial, with a free tier for small revenue. Check the current
  terms at juce.com before distributing closed-source.

## Code map

* `Source/SilenceEdit.h`: the engine: analysis, pause detection, edit list, crossfaded rendering. No JUCE dependency.
* `Source/Filters.h`: the hum filter (24 dB/oct high-pass) used for detection.
* `Source/App/AudioFileIO.h`: streaming analyse and export, shared by the app and the tests.
* `Source/App/MainComponent.*`: window, controls, playback.
* `Source/App/WaveformView.*`: level view with cuts, threshold and playhead.
* `Source/App/EditedAudioSource.h`: plays the edit from disk, so the preview matches the export exactly.
* `tests/EditTests.cpp`: engine checks on synthetic voice + hum + room tone.
* `tests/IoTest.cpp`: writes real WAV/FLAC files, exports them through the app's code, and verifies the result sample by sample.

## Licence

DeadAir is free software under the [GNU AGPLv3](LICENSE). It is built on JUCE (AGPLv3) and
includes Steinberg's ASIO SDK (GPLv3) on Windows.
