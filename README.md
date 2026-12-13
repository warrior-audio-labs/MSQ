# MSQ

This is MSQ, a plugin for VCV rack. MSQ simple name but a complex generative melodic sequencer. I wanted to be able to generate interesting patterns over a full bar range And much like DSQ, I really struggled with this design, and only got it nailed down until recently. This plug in is the result of that design. It has been vibe-coded with AI, open code specifically. I am not a software developer and do not claim to be. If you are a user, then feel free to enjoy this plugin and report any bugs or errors that you find. And if you are a developer and feel you can make a meaningful contribution to this project, then please submit your contributions for review.

A RackAccess-friendly generative melody sequencer for VCV Rack — the melodic
sibling of DSQ. MSQ generates stored melody patterns of up to 64 steps (four
bars of sixteenths) from a root and scale across an octave range, with length,
density, step probability, fills, development, pattern shift, lock, mutate,
direction shapes, transpose, gate length, and swing — plus the shared
eight-transform system (including MSQ-only Glissando and Arpeggio) that
commits into the stored pattern on demand, by trigger pulse, or automatically
every cycle, with one-level undo.

## Using MSQ with VoiceOver and RackAccess

Tab order follows the panel groups. Generation controls: **Clock Source**
(Internal/External), **BPM** (30–300), **Run**, **Reset**, **Length**
(1–64 steps), **Density** (percent), **Step Probability** (percent), **Root**
(spoken by note name), **Scale** (Chromatic, Major, Minor, Pentatonic Minor,
Pentatonic Major, Dorian, Mixolydian, Phrygian, Lydian, Harmonic Minor;
spoken by name), **Octave Min** / **Octave Max**, **Gate Length** (percent),
**Swing** (percent), **Direction** (Forward, Reverse, Ping-Pong, Random),
**Generate Pattern**, **Mutate Pattern**, **Clear Pattern**, **Pattern Lock**,
**Pattern Shift** with **Pattern Shift Bars** (1–64 bars), **Transpose**
(−24 to +24 with a Semitones/Octaves unit switch), **Rhythm Mode**
(Euclidean / Random / Turing), **Fills**, **Chance** (percent),
**Development** (Off, Evolve Every Bar, Evolve Every 4 Bars, Build, Fill Every
4th Bar), and **A/B Chance** (percent).

**Transform band** (between the generation rows and the outputs):

- **Transform** selector — Recombine, Chop, Connect, Span, Time Warp,
  Quantize, Glissando, Arpeggio, spoken by name.
- **Transform Amount** — 0–100%, spoken percent.
- **Transform Auto-Apply** — commits the selected transform at every
  pattern-cycle boundary (blocked by Pattern Lock).
- **Apply transformation** button — applies now, committing into the stored
  melody with a one-level undo snapshot first.
- **Transform option 1–3** — focused secondary controls whose names and
  spoken options follow the selected transform; each transform remembers its
  own settings.

Transforms, briefly: **Recombine** permutes pitch, rhythm, velocity, or gate
length among steps (Shuffle, Mirror, Rotate). **Chop** bursts each note into
repeats within its step. **Connect** fills resting steps between notes with
ghost notes. **Span** sets gate articulation (Legato, Tenuto, Staccato).
**Time Warp** commits per-step timing curves. **Quantize** pulls timing
deviations toward a grid. **Glissando** (MSQ only) commits per-step pitch
glide times. **Arpeggio** (MSQ only) subdivides steps into arpeggiated notes
across a scale-degree range, committed into the stored melody. Applying while
playing takes effect immediately for steps still to come.

**Outputs:** **Pitch 1V/Oct**, **Gate**, **Velocity**, and **End of Cycle**.
**Inputs:** **Clock**, **Reset**, **Run**, **Density CV**,
**Probability CV**, and **Transform trigger** (gate or pulse applies the
selected transform hands-free).

Old patches load with transform defaults (Recombine, 100%, Auto-Apply Off)
and behave exactly as before if a transform is never applied.

## Controls reference

| Control | Range | Default | Spoken value |
|---|---|---|---|
| BPM | 30–300 | 120 | BPM number |
| Length | 1–64 steps | 16 | steps |
| Density / Step Probability / Chance / A/B Chance | 0–100% | 60 / 100 / 100 / 0% | percent |
| Root | C–B | C | note name |
| Scale | 10 scales | Major | scale name |
| Octave Min / Max | 1–7 | 3 / 5 | octave numbers |
| Gate Length | 1–100% | 50% | percent |
| Direction | Forward / Reverse / Ping-Pong / Random | Forward | label |
| Transpose | −24 to +24 | 0 | semitones/octaves |
| Rhythm Mode | Euclidean / Random / Turing | Euclidean | label |
| Transform | 8 transforms | Recombine | transform name |
| Transform Amount | 0–100% | 100% | percent |
| Pattern Shift Bars | 1–64 bars | 4 bars | bars |

## Ports

| Port | Type | Notes |
|---|---|---|
| Clock / Reset / Run inputs | CV in | transport |
| Density CV / Probability CV inputs | CV in | generation modulation |
| Transform Trigger input | CV in | applies the selected transform |
| Pitch 1V/Oct output | CV out | melody pitch |
| Gate output | CV out | note gates |
| Velocity output | CV out | per-step velocity |
| End of Cycle output | CV out | pulse at each pattern cycle boundary |

## Building from source

Requirements: [VCV Rack](https://vcvrack.com/) 2.x and the
[Rack SDK](https://vcvrack.com/downloads/) for your platform, plus GNU Make and a
C++11 compiler. This plugin has no extra dependencies.

```
export RACK_DIR=/path/to/Rack-SDK
make            # build plugin.dylib / plugin.dll / plugin.so
make dist       # create dist/MSQ-<version>-<os>-<cpu>.vcvplugin
make install    # build and install into your Rack user plugins folder
```

On Windows, build inside MSYS2 (mingw64 shell) with the Windows Rack SDK.
GitHub Actions builds all four packages (macOS x64 and ARM64, Windows x64,
Linux x64) on every push; pushing a tag such as `v2.0.0` publishes them as a
GitHub Release (the tag must match the version in `plugin.json`).

Design documentation lives in `MSQ_Transform_System_Design.md`.

## Installation

Manual install: unzip the `.vcvplugin` package into Rack’s user plugins folder
(`Documents/Rack2/plugins-mac-arm64/` on macOS ARM64, `plugins-win-x64/` on
Windows, `plugins-lin-x64/` on Linux), then restart Rack. Or use `make install`
when building from source.

## Licence

MSQ is free software under the **GNU General Public License v3.0 or later**
(see the `LICENSE` file). Original implementation; no third-party code or
content is included.
