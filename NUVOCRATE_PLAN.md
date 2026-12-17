# NuvoCrate: a local sample manager with a DAW link

Working names: **NuvoCrate** (the app) and **NuvoCrate Link** (the VST3). Mock-up: [NUVOCRATE_MOCKUP.html](NUVOCRATE_MOCKUP.html).

A standalone app for browsing, auditioning and organising the samples already on your drives, in the DAW's tempo and
key. It borrows Loopcloud's workflow: a browser with filters, previews kept in sync with the DAW, a small multi-layer
editor, drag to the DAW, and a plugin that streams audio into the DAW. **It has no store, account, cloud, points or
downloads.** Every sample is a file you already have. NuvoCrate never moves, renames or rewrites it.

---

## 1. What to take from Loopcloud, and what to leave out

| Loopcloud                                                   | NuvoCrate                                                                          |
| ----------------------------------------------------------- | ---------------------------------------------------------------------------------- |
| Browser with tags, BPM, key and type filters                | Kept. Tags come from folder names, file names and analysis, not a store's catalog. |
| Preview at the DAW's tempo and key via the plugin           | Kept. This is the core feature.                                                    |
| Multi-track editor (layers, slicing, FX)                    | Kept, smaller: 4 layers, trim/slice/reverse/fade, no FX rack in v1.                |
| Drag edited audio to the DAW                                | Kept. Renders a WAV and starts an OS drag.                                         |
| Plugin streams audio into a DAW track                       | Kept: NuvoCrate Link.                                                              |
| "Find similar" search                                       | Kept, computed locally from audio features (phase 4).                              |
| Store, sample packs, points, accounts, cloud sync, upsells   | **Left out.**                                                                      |
| Library in the cloud                                        | Left out. The library is a database on disk with drive-relative paths.             |

---

## 2. Architecture

```
 ┌──────────────── DAW ────────────────┐            ┌──────────── NuvoCrate (standalone) ────────────┐
 │  Track ── NuvoCrate Link (VST3) ─────┼─ control ──▶ Session: tempo, ppq, playing, time sig, key   │
 │           • host tempo / ppq / play  │  (pipe)    │ Library DB · Analysis workers · Browser UI      │
 │           • session key (3 sources)  │            │ Preview engine (Signalsmith Stretch, WarpMap)  │
 │           • audio out (main + 4 aux) ◀─ audio ────┤ renders at host rate, phase-locked to host ppq  │
 └──────────────────────────────────────┘  (shm)     └────────────────────────────────────────────────┘
```

- **One app, any number of plugin instances.** The first Link instance in a DAW project is the **session master**: its
  transport drives previews. Other instances are output taps, for example one per layer on its own DAW track.
- **Control channel:** a local named pipe / Unix socket (`juce::InterprocessConnection`) with small versioned
  messages: `hello{instanceId, hostName, sampleRate, blockSize}`, `transport{bpm, ppq, isPlaying, timeSig, barStartPpq}`
  at ~30 Hz plus on every change, `sessionKey{tonic, mode, source, confidence}`, `routing{output}`, and from the app
  `nowPlaying{sampleId, layer}`.
- **Audio channel:** one shared-memory ring per instance (`juce::MemoryMappedFile` / named shared memory). It is a
  lock-free single-producer, single-consumer float ring stamped with the host sample position. The app renders ahead
  of the host. The plugin reads at its own position, so the plugin's audio thread never blocks or allocates and never
  waits on the app. On underrun it plays silence and raises a flag that the UI shows.
- **Timing:** the plugin reports a fixed latency (`setLatencySamples`, default 1024 samples at 48 kHz, user-settable).
  The app renders that far ahead from the reported ppq, so DAW delay compensation lands previews on the grid.
- **Sample rate:** the app renders at each instance's host rate (a per-instance resampler), so the DAW never resamples.
- **App closed:** Link shows "Open NuvoCrate" and passes audio through untouched. Opening the app from the plugin
  launches it.
- **Offline bounce:** the DAW renders faster than real time, so streamed audio can't keep up. Link detects
  `isNonRealtime()` and warns. The answer is to drag the sample into the DAW (as Loopcloud does).

### Where the session key comes from (the DAW does not send one)

VST3 hosts send tempo and position but no key. Link offers three sources, picked in a tray (`LISTEN | TRACK NAME |
MANUAL`):

1. **LISTEN** (default): Link analyses its own input with ModeMatch's streaming `rk::KeyAnalyzer` and `ModeDetector`.
   Put it on the master bus or a music bus. It needs about 30 s of playback to settle and shows its confidence. The
   result can be locked (ModeMatch's Lock mode).
2. **TRACK NAME:** a Camelot label in the host track name ("8A Session") is read from `updateTrackProperties`, as in
   ModeMatch.
3. **MANUAL:** a key/mode picker in the plugin or the app.

---

## 3. Analysis: what is reused

Today the two projects hold the code in two copies. NuvoCrate is the moment to do ModeMatch PLAN 4a's "one shared
library": a static library **`nuvo-analysis`** (header-only where it is now), used by all three products, with
ModeMatch's tests and NuvoDeck's 240-loop key test moved into it.

| Need                          | Source                                                                                | Notes for samples                                                                                                                                                                                                                                                         |
| ----------------------------- | ------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Tempo                         | NuvoDeck `BpmDetector::estimateTempo` (onset autocorrelation, then whole-file comb)  | Needs at least 2 s of audio. Range folding (`foldIntoRange`) stays, but a loop's **length** decides: see "Loop tempo" below.                                                                                                                                              |
| Beat 1, hits                  | NuvoDeck `TransientDetector` (to the sample) + `refineBeatOne`                        | Hits also give slice points for the editor.                                                                                                                                                                                                                               |
| Loop or one-shot, drum or not | `TransientDetector` percussiveness (0..1)                                             | ≥ 0.5 means a drum loop. With no loop length and under ~2 s, it is a one-shot.                                                                                                                                                                                            |
| Stretch map                   | NuvoDeck `WarpMap`                                                                    | One straight segment for most loops. Its markers are editable in the editor.                                                                                                                                                                                              |
| Key of tonal loops            | NuvoDeck `KeyDetector` (Temperley profiles, Pearson) → ModeMatch `ModeDetector`       | Majors and minors as in NuvoDeck. The seven modes are shown when ModeDetector is sure. Camelot from `MusicalKey`.                                                                                                                                                          |
| Bass loops                    | ModeMatch `KeyFrameAnalyzer` `lowPeaks` (35–100 Hz) and the bass-tonic stage          | KeyDetector's band starts at 100 Hz, so a sub-bass line would read as no key without this.                                                                                                                                                                                |
| Root of one-shots             | ModeMatch `SpiralAnalyzer` (YIN + harmonic grouping), run offline over the sustain    | Gives a note name plus cents (an 808 at "F1 −12 ct"), so one-shots can be pitched to the session key.                                                                                                                                                                     |
| Chord stabs                   | ModeMatch chord qualities (maj, min, 7, dim, sus4) + the percussion mask              | Labelled "Cm7 stab". Pitched by root.                                                                                                                                                                                                                                     |
| Tuning                        | ModeMatch tuning estimate (cents, A4 Hz)                                              | Shown, and corrected on playback if the user asks for it.                                                                                                                                                                                                                 |
| Energy                        | NuvoDeck `EnergyScore`                                                                | Run over the whole sample, not the first five minutes. Shown as E1–E10 against the library.                                                                                                                                                                               |
| Playback stretch and pitch    | NuvoDeck `KeylockEngine` (Signalsmith Stretch, MIT)                                   | `StudioHiFi` for previews. A plain resample (pitch follows speed) is an option for drums.                                                                                                                                                                                 |
| Real-time session key         | ModeMatch `rk::KeyAnalyzer` streaming port                                            | Runs inside Link. It stays asleep when the source isn't LISTEN.                                                                                                                                                                                                           |

### Loop tempo (new, small)

Sample BPM is easier than track BPM because a loop is almost always a whole number of bars:

1. Candidates: for 1, 2, 4, 8 and 16 bars (also 3 and 6 for 3/4), `bpm = bars × beatsPerBar × 60 / duration`. Keep
   the ones from 60 to 200 BPM.
2. Score each candidate with `BpmDetector::combScore`. Pick the one nearest `estimateTempo`'s answer, unless another
   candidate's comb score is clearly higher.
3. Use the filename as a prior: a token such as `124bpm`, `_124_` or `124 BPM` (and a key token such as `Am`, `F#min`
   or `8A`), as ModeMatch already cross-checks Camelot labels in track names. When the filename disagrees with the
   analysis by more than 1 BPM or by key, the row gets a small `≠` mark that opens both readings. The analysis wins
   unless the user pins the filename's value.
4. Acid, REX and Apple Loops metadata (the WAV `acid` chunk, `smpl` loop points) wins when it is present.

### Analysis jobs

- A background pool (cores − 1). Each job decodes, analyses, writes the database row, and **never touches the
  source file**. Results also go to an optional sidecar in the app's data folder, not beside the sample.
- Order: new folders first, then whatever is visible in the browser, then the rest. A library of 100k samples (mostly
  under 10 s) should finish in roughly 20–40 minutes on 8 cores. This is a target to measure, not a promise.
- Changes on disk are picked up by a folder watcher (NuvoDeck `DriveWatcher`'s pattern: polling off the message thread,
  and a sleeping drive never freezes the UI).
- Every result records its analysis version, so improving an algorithm re-runs only the stale rows.

---

## 4. Library

- **Storage:** one database per computer, in the app's data folder (decision 4). SQLite with FTS5 (vendored
  amalgamation). This **departs from NuvoDeck's JSON `.ndlib`**: sample
  libraries reach 100k–500k files, too many for one JSON document held in RAM and saved whole. Kept from NuvoDeck:
  **drive-relative paths** (the library works when the drive mounts as a different letter or on a Mac), atomic saves,
  and a plain export (JSON) for transparency.
- **Tables:** `samples` (path, drive id, size, mtime, hash, duration, rate, channels, type, bpm, bars, key, mode, root,
  cents, chord, energy, percussiveness, analysis version), `tags`, `sample_tags`, `collections`, `collection_items`,
  `favourites`, `ratings`, `history` (recently auditioned or dragged), `features` (vectors for "similar", phase 4).
- **Sources tree:** Folders (watched roots), Collections (user lists, like crates), Smart collections (saved
  filters), Favourites, Recent, Dragged to DAW.
- **Auto-tags:** tokens from folder and file names mapped through an editable dictionary (`kick`, `kck`, `bd` → Kick;
  `vox`, `vocal` → Vocal; …), plus analysis tags (Drum loop, Tonal loop, One-shot, Bass). User tags sit on top and are
  never overwritten.
- **Duplicates:** content hash. Duplicates are shown once with their locations listed, never deleted.

---

## 5. The app

Layout follows the NuvoDeck MOUSE layout: one continuous surface, titled modules, short choices as trays of keys,
values in wells with − / +, state in colour and never by hover alone. The theme tokens are NuvoDeck's `Theme.h`.
**Layers A–D use the four slot colours** (cyan, pink, violet, tangerine), so NuvoDeck users read them at once.

1. **Top bar:** wordmark; view tray `BROWSE | EDIT`; the **DAW strip** in wells: link state (dot + host name), host
   tempo, transport (playing/stopped), bar.beat, session key with its source and Camelot code; `SYNC` (follow DAW
   tempo), `KEY` (follow session key) and `QUANT` (`OFF | BEAT | BAR`, when a preview starts).
2. **Sources** (left column): the tree above, with counts, and `+ FOLDER`.
3. **Find:** search (FTS on name, path, tags), then the filter line: `TYPE` tray (`ALL | LOOPS | ONE-SHOTS`), `BPM`
   range in two wells, `KEY` menu plus a **`FITS SESSION`** toggle (same key, relative, ±1 on the Camelot wheel),
   `BARS`, `ENERGY`, and a row of tag chips.
4. **Results table:** play key, mini waveform, name, type, BPM, key (Camelot), bars or root note, tags, energy, rating.
   Arrow keys move and audition (Loopcloud's habit). Space plays and stops. `F` toggles favourite. Rows that fit the
   session key get a quiet blue key cell. Rows still being analysed show "…" in their cells.
5. **Preview:** a large waveform with the beat grid and slice markers; sample tempo → DAW tempo; key → session key,
   with the shift in semitones and a manual `− / +` transpose; `REVERSE`; `LOOP`; level; `TO LAYER A–D`; and a
   **drag handle** that renders the processed audio (stretched, pitched, trimmed) to a WAV and starts an OS drag
   (`DragAndDropContainer::performExternalDragDropOfFiles`). Renders go to a cache folder that the user can clear.
6. **Inspector** (right column): file facts, analysis readings with their confidence, filename readings if they
   differ, tags (editable), collections, and `SHOW IN EXPLORER`.

**Edit view (layers):** four lanes, A–D, each holding one sample in the session tempo and key, with trim, slice
(at hits from `TransientDetector`), per-slice mute/reverse, fade, gain, pan and semitone shift. Each lane can go to
Link's main output or to its own aux output. `DRAG ALL` renders the mix, and `DRAG STEMS` renders one WAV per lane.

---

## 6. NuvoCrate Link (VST3)

Small, fixed size (about 580 × 220 logical px), in the same MOUSE look. Effect plugin, stereo in/out plus 4 stereo
aux outs (`Layer A–D`). Mono-in/stereo-out hosts are handled.

- **Header:** wordmark, a link dot (green: linked; amber: app open, this is not the session master; grey: app not
  running), `OPEN APP`.
- **Readouts (wells):** host tempo, bar.beat, session key + Camelot + confidence ring.
- **KEY SOURCE tray:** `LISTEN | TRACK NAME | MANUAL`, with `LOCK` beside it (holds the current key).
- **ROLE tray:** `SESSION | OUTPUT ONLY`. One instance per DAW project is SESSION. Making a second one SESSION hands
  the role over.
- **OUTPUT tray:** `MIX | A | B | C | D` (what this instance's main out plays), plus `AUX` (send each layer to its own
  aux pair).
- **Now playing:** sample name, a small waveform with a playhead, the output meter, and an underrun flag in red.
- **INPUT** toggle: pass the track's own audio through (default on), or replace it.
- State saved with the DAW project: key source, manual key, role, output, latency.

**Build:** JUCE (the same version as NuvoDeck and ModeMatch), VST3 first (the VST3 SDK is MIT since 3.8). AU and
CLAP come later through ModeMatch's existing CMake setup and clap-juce-extensions. Validate with pluginval at
strictness 10, as in ModeMatch's CI.

---

## 7. Phases

| Phase                           | Delivers                                                                                                                                                                                                                                                            | Done when                                                                                                                                  |
| ------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| **0. `nuvo-analysis`**          | Shared library extracted from NuvoDeck and ModeMatch. Loop tempo and the filename parser. A one-shot root from YIN. `nuvocrate-cli --analyze <file/folder>`.                                                                                                        | NuvoDeck and ModeMatch build against it with their tests green. A labelled test set of ~500 samples scores ≥ 95% BPM (±0.5) and ≥ 85% key (MIREX weighted). |
| **1. Library + browser**        | SQLite library, watched folders, analysis pool, sources tree, find and filters, table, plain preview (no DAW), inspector, tags, collections.                                                                                                                         | A 100k-file library scrolls and filters in < 50 ms per keystroke. Unplugging and replugging a drive keeps every row.                       |
| **2. Link v1**                  | VST3 plugin, pipe + shared memory, session master, tempo/ppq sync, `MANUAL` and `TRACK NAME` keys, stretched and pitched preview into the DAW, `QUANT` start, drag-render to the DAW.                                                                                | Previews land on the grid within ±1 ms in Ableton Live, Bitwig, Cubase, Studio One, Reaper and FL Studio at 44.1/48/96 kHz. pluginval passes. |
| **3. Listen + layers**          | `LISTEN` key source (ModeMatch streaming), the Edit view with 4 layers, aux outputs, `DRAG ALL` / `DRAG STEMS`.                                                                                                                                                     | The listened key matches ModeMatch's shown key on the ModeMatch test songs.                                                                |
| **4. Similar + polish**         | Feature vectors (chroma, spectral shape, onset profile, MFCC-like bands) and "find similar", duplicates view, smart collections, macOS build (AU).                                                                                                                  | User testing.                                                                                                                              |

---

## 8. Risks

- **Clock drift between app and DAW:** the app never runs its own clock. Every rendered block is placed by the host
  sample position in the last `transport` message. Large jumps (loop, seek) flush the ring, and the plugin crossfades
  over 5 ms.
- **Several DAWs at once,** or two projects open: each DAW process has its own session master. The app follows the one
  the user last touched, shown in the DAW strip.
- **The app's audio device** (headphones preview while no DAW is linked) and Link output must not both play: when a
  session master is linked, preview goes through Link only, unless `CUE TO PHONES` is set.
- **Licence:** NuvoCrate, NuvoCrate Link and `nuvo-analysis` are AGPL-3.0, like ModeMatch (decision 6). Code taken
  from NuvoDeck is published under AGPL-3.0 when it moves, as `KeyDetector` already was in ModeMatch. Everything
  bundled must be compatible: Signalsmith Stretch and Linear (MIT), SQLite (public domain), the VST3 SDK (MIT since
  3.8) and JUCE (AGPL-3.0 or commercial) all are. Each repo carries `LICENSE`, `CONTRIBUTING.md` and
  `THIRD_PARTY_NOTICES.md` in ModeMatch's form.
- **Formats:** WAV, AIFF, FLAC, MP3 and OGG through JUCE. REX2 needs the Propellerhead SDK (licence): leave it out of
  v1.

---

## 9. Decisions (owner, 2026-12-06)

1. **Name:** NuvoCrate (app) and NuvoCrate Link (VST3) for now. Check the trademark before release, as was done for
   Mode Match.
2. **Scope:** a standalone app plus the VST3 companion only. Integration with NuvoDeck (for example NuvoDeck's
   Samples tree reading NuvoCrate's database) is deferred. Keep the database schema and `nuvo-analysis` free of
   NuvoCrate-only assumptions so that integration stays possible later.
3. **Session key:** LISTEN is the default key source, with Link on the master bus. The ~30 s settle time is accepted.
   ARA 2 ("key of the selected DAW clip") is not planned.
4. **Database:** one per computer (in the app's data folder), not one per sample drive. Paths stay drive-relative so a
   drive keeps its rows when its letter or mount point changes.
5. **Plan defaults accepted:** SQLite + FTS5 for the library, a named pipe for control, a shared-memory ring for audio,
   a fixed reported latency, the loop-tempo rule (whole bars, filename as a cross-check), 4 layers, and the phase
   order in section 7.

6. **Licence:** NuvoCrate and NuvoCrate Link use the same licence as ModeMatch: GNU AGPL-3.0. `nuvo-analysis` does
   too, so it can take ModeMatch's code unchanged. See section 8.

---

## 10. IP & licensing checklist (not legal advice; have an IP attorney confirm before commercial release)

| Item | Status / action |
|---|---|
| Product names | "NuvoCrate" and "NuvoCrate Link" are working names. **Owner to do:** a trademark search in class 9 (software) and 15 (musical instruments), as was done for Mode Match. "Link" alone is Ableton's ("Ableton Link"); keep it only as part of the full name and never as "Link sync". |
| Loopcloud (Loopmasters / Focusrite) | No code, assets, artwork, icons, names or text copied. The workflow ideas (filter browser, DAW-synced preview, layers, drag to DAW, a plugin that streams audio) are ideas, which copyright doesn't protect. The look is NuvoDeck's own. Never use "Loopcloud" in the product, store page or marketing except as a plain comparison, if at all. **Owner to do:** a quick patent search on "streaming audio from a host application into a DAW plugin in tempo sync" (Loopcloud, and the long-retired ReWire). |
| Mixed In Key / "Camelot" | MIK trademark. Codes shown descriptively, as in NuvoDeck and Mode Match. Credited in THIRD_PARTY_NOTICES.md. Keep "Camelot" out of names and headlines. |
| NuvoDeck and Mode Match code | Same author. Confirm it is owned outright (no employer or client claim). Moved into `libs/nuvo-analysis` under AGPLv3, as Mode Match already does; NuvoDeck itself stays closed. |
| Contributions | CONTRIBUTING.md carries Mode Match's terms (AGPLv3 plus a relicence grant to the maintainer), so outside work can still go back into NuvoDeck. |
| JUCE | Used under its AGPLv3 option; binaries are AGPLv3. |
| VST3 SDK | MIT since 3.8 (the copy in JUCE 9). The VST name and logo follow Steinberg's usage guidelines. |
| Signalsmith Stretch, Signalsmith Linear | MIT. Licence texts in `third_party/signalsmith/`, listed in THIRD_PARTY_NOTICES.md. **To do at release:** ship both licence texts in the zip and show them in an About box. |
| SQLite | Public domain. |
| Inter font | SIL OFL 1.1. Licence text beside the fonts; ship it in the release zip. |
| Key profiles (Krumhansl, Temperley) | Published research data; cited in THIRD_PARTY_NOTICES.md. |
| User samples | The app only reads the user's files and never uploads, copies or redistributes them. Drag renders are made from the user's own files on the user's machine. |
| REX2 | Not supported (the SDK is licensed separately). |

---

## 11. Status (2026-12-06)

Built and tested on Windows (Visual Studio 2026, JUCE 9.0.1). Everything below has a test unless marked otherwise.

| Phase | State |
|---|---|
| **0. `nuvo-analysis`** | **Done here.** Library extracted (NuvoDeck's tempo, key, energy and warp code; Mode Match's `rk::` key engine), loop tempo, filename parser, YIN root, one-shot kind, similarity features. `nuvocrate_cli --analyze` and `--benchmark labels.csv`. Mode Match's own test suite passes when built against it. **Not done (needs the owner):** moving NuvoDeck and Mode Match themselves onto the library (their repos were left untouched), and the ~500-sample labelled benchmark. |
| **1. Library + browser** | **Done.** SQLite + FTS5 library (one per computer, drive-relative paths), scanner with analysis pool and what's-on-screen-first priority, sources, find and filters, results, preview, inspector, tags, collections, smart collections (SAVE), duplicates. 100,000 rows: every filter, including the id query and the visible rows, under 30 ms (target 50) in `NuvoCrateCoreTests`. Files that go missing keep their rows, tags and ratings (tested); paths are stored per volume serial, but unplugging a real drive has not been tried. |
| **2. Link v1** | **Built.** VST3, control socket, shared-memory ring, SESSION role, tempo/ppq sync, MANUAL and TRACK NAME keys, stretched and pitched preview, OFF/BEAT/BAR start, drag-render. Tested in-process and with the built `.vst3` loaded through JUCE's VST3 host: hello, role, latency reported, hits on the beat within 2 samples after compensation, INPUT pass-through exact. **Not done (needs the owner):** the ±1 ms check in real DAWs (Live, Bitwig, Cubase, Studio One, Reaper, FL Studio) at 44.1/48/96 kHz. pluginval runs in `.github/workflows/build.yml`; not run locally (not installed). |
| **3. Listen + layers** | **Built.** LISTEN (Mode Match's streaming key analyser on the plugin's input), EDIT view with layers A-D, aux outputs, DRAG ALL and STEMS. **Not done:** the "matches Mode Match on its test songs" check (the songs are not in the repo). |
| **4. Similar + polish** | **Mostly built.** Feature vectors and "Find similar sounds", duplicates, smart collections. **Not done:** macOS build and AU (needs a Mac). |

### Changes from the plan above

- **Control channel:** a localhost TCP socket (127.0.0.1:52881, `juce::InterprocessConnection`), not a named pipe: the
  same code on Windows and macOS. Audio still goes through the shared-memory ring.
- **Latency:** fixed per instance at `max(2048, next power of two ≥ 2 × max block)` samples, not 1024: 1024 was not
  enough headroom at large host buffers. Not user-settable yet.
- **Offline bounce:** Link waits up to 500 ms per block for the app instead of only warning, so a bounce usually
  carries the preview. The editor shows "bouncing"; dragging is still the reliable way.
- **Hear in the app too** (the plan's `CUE TO PHONES`): the setting exists, but while a DAW is linked the app's own
  device stays silent. Stub.
- **Link's now-playing** shows the name and a meter, not a waveform with a playhead.
- **EDIT lanes:** 16-step slice mutes, but no trim or per-slice reverse yet.
- **Dragging a results row** gives the original file; the preview's DRAG handle gives the processed render (tempo,
  key, layers).
- **Tempo cross-check:** a filename tempo at half or double the detected one counts as agreement, not a disagreement.
- **One-shot roots:** YIN's floor is 40 Hz, so a root below E1 reads an octave (or a harmonic) up. Left as in
  Mode Match's code.
- **Rendering quality (fixed 2026-12-06):** a sample whose rate differed from the DAW's or the device's came out at
  the wrong pitch and garbled (the rate change was folded into the stretch's transpose). Now the stretch runs only for
  a real tempo or key change, at the file's rate, and the rate change is a separate windowed-sinc resample; the players
  read with a 16-tap windowed sinc instead of linear interpolation and wrap loops without a sub-sample jump. Sine tests
  in `NuvoAnalysisTests` and `NuvoCrateCoreTests` hold it (> 90 dB clean through the player).
- **Moved and renamed files (2026-12-07):** a new file whose content matches a missing sample (whole-file hash,
  preferring the same name; for a sample never hashed, the same name, size and date) takes over the missing row, with
  its tags, rating, collections, pins and readings. It is analysed again only when the new name or folders read
  differently. Matched after every watched folder is walked, so a pack can move between them. The scan report counts
  them ("moved or renamed"). Still found by the periodic rescan; there is no filesystem watcher yet.
- **LEVEL MATCH and START AT SOUND (2026-12-07, Settings, PREVIEW, both on by default):** samples preview at about
  -14 LUFS (BS.1770 with gating; loops by integrated loudness, one-shots by their loudest 400 ms; at most +12 dB, and
  never past -1 dBFS sample peak). This applies to what plays and to the layers' renders, but not to the preview's
  DRAG, which keeps the file's level. One-shots skip the silence before their first sound (40 dB below the peak, 1 ms
  preroll and fade in), in the DRAG render too. Loops keep their start, on the bar. Both are measured when a sample
  loads (`nuvo/analysis/Loudness.h`), so nothing is stored and older libraries need no re-analysis.
- **Keys (2026-12-07, analysis version 3):** a key the file name states with its mode ("Gm", "F#min", "8A") is the
  sample's key (source "file name"), as the pack labelled it; a bare note letter is not used. For the rest, major or
  minor is decided on the engine's tonic by the minor 3rd and 6th against the major ones, less the leak of the tonic's
  and the 4th's 5th harmonics (the engine, built for songs, read lone minor bass lines and arps as major). Measured with
  `nuvocrate_cli --benchmark` (detector only, name keys off) on 1,733 name-labelled samples from the owner's packs:
  exact 242 -> 635, MIREX 25.9 % -> 48.2 %, minor read as major 439 -> 48; on 576 synthetic loops of known key, majors
  206 -> 208 and minors 104 -> 124 of 288. The tonic itself is still the engine's (about half right on these loops:
  fragments often don't show the song's key). Libraries re-analyse once on the version change.
- **One-shot pitch (2026-12-07, analysis version 4):** NuvoCrate's own tracker (`OneShotPitch.h`) replaces the shared
  engine's YIN root, whose range stopped at 40 Hz (a D#1 sub read E1). YIN through the FFT with windows for 25 Hz,
  then a second pass sized to the note found (a short kick or a glide is followed to its end); frames that hold one
  pitch are grouped and the strongest group is the note; the spectrum then checks it. A period whose harmonics 1-3
  are empty is several notes' common period (a chord), and its harmonics' share of the energy, how much of the sound
  it covers, how much it dominates, and a tuning near a quarter tone set the confidence. In the analysis: a sure pitch
  (>= 0.6) is the root, flagged against a note in the name; else the name's note (a bare letter counts here); else
  an uncertain pitch; else a chord, only when the sound is periodic (no chords read from noise), and sure only when
  the chord's root is also the notes' common period. Roots under 0.6 show as "~C2", dimmed. One hit is no longer a
  loop (a 1.5 s 808 fits "1 bar at 160 BPM"). `nuvocrate_cli --pitch-bench`: on 308 synthetic one-shots (subs and
  808s from A#0, kicks, saws, squares, plucks, piano-like, supersaws, missing fundamentals, chords, noise) the tracker
  is never wrong (the old root finder: 21 wrong, 20 of them sure), within 1 cent on average; the full analysis' 9
  sure mistakes are minor 7ths read as their relative major's 6th (the same notes). On 893 of the owner's one-shots
  whose name's note an independent measurement confirms, sure mistakes 78 -> 10 (several of those are kicks and
  dyads whose label is itself debatable).
- **Two notes at once (2026-12-07, analysis version 5, schema v5):** before YIN, the tracker looks for two harmonic
  series a musical interval apart (P5, P4, M3, m3, M6, m6, M10) that hold the body's energy, with the shared period's
  other harmonics empty (a single note, even without its fundamental, sounds on them). Both notes are kept
  (`lower_midi`, `upper_midi`; inspector NOTES, column "D3/A" when the root is on top). The root: the note the name
  gives when it gives one of them (labels of fourths name the lower note 5 times in 12); else the lower for a fifth
  or a third (sure, 0.75), the upper for a fourth or a sixth (0.5, shown uncertain). On 1,152 synthetic dyads (four
  timbres, three balances) both notes are read in 966 of the 1,008 that are two notes to the ear, never a wrong pair;
  no single note of the 308 synthetic one-shots reads as two. On the owner's library: 74 found; of the 50 verified,
  the right root 39 before -> 43 by the rule -> 49 with the name. A key in a one-shot's name ("Cm", "Ebmaj") no
  longer disagrees with a note of its tonic chord (a "Cm" vocal sung on G fits its key); a bare letter still names
  the note.
- **Chords from their bass, kicks as tuning (2026-12-08):** the tracker also reports the lowest note heard. The chord
  stage knows only triads and read a minor 7th as the major triad on its 3rd (Cm7 as Eb); a bass a minor 3rd under a
  major triad, and not in it, now names the minor 7th (synthetic min7 stabs 9 wrong -> 0; library: 3 labelled roots
  gained, none lost). The same rule for major 7ths and m7b5 lost more labelled roots than it found and is not made,
  and a bass on the root does not make a chord's root sure (pads stand on their fifth; labels name the key). A chord's
  root sits in its bass's octave. Kicks: neither the settled tone nor the sweep's start matches pack labels (they miss
  by a semitone either way, and several kicks sit a quarter tone between notes), so a drum's root shows its cents in
  the list ("G1 -40 ct"), a name a semitone off is shown (NAME SAYS) but not flagged, and two or more is flagged (on
  the library's surely pitched kicks: 24 agree, 11 a semitone off, 8 flagged). Also fixed: the inspector's ROOT
  never showed its cents (it passed cents where a note was expected).
- **Named tempos win, keys match to the key (2026-12-08, analysis version 6):** a tempo in the file name at which the
  length is a whole number of bars (any number, 3 and 6 included, within 2 % and a quarter of a beat) is taken whatever
  the beat finder heard; it had been dropped whenever the beat finder's tempo wasn't an octave of it, and it misreads
  syncopated leads, pads and FX at 3:4, 4:5 or 9:10 of the tempo (2,279 of the library's 6,649 named loops). The beat
  finder's whole-bar reading comes next (a loop named 93 that is 2 bars at 85 keeps 85, flagged); with neither, the
  name's tempo as given (tails, song-length stems). An ACID tempo that doesn't make the file's length (a 120 default on
  a 128 loop) gives way to a name that differs. Library re-run: 2,207 of the 2,250 wrong are now the name's tempo, the
  43 left are fills and FX with tails where the beat finder's whole bars win; of 600 that were right, none changed.
  Key matching: a keyed sample fits only the session's key or its relative (the same Camelot number), and otherwise
  moves to that key in its own mode, even when a neighbour on the wheel is nearer (Am in Dbm: +4, not -1 to Abm);
  the session key shows its name with its code ("8A Am > 12A Dbm +4").
- **Auto tags (2026-12-18, schema v6):** tags are read from a file's name and folders when the scanner first sees it,
  not after its analysis, so a new pack is found by tag at once. The dictionary (`TagDictionary` in
  `nuvo/analysis/SampleHints.h`) reads phrases of up to four words, longest first ("full mix", "hi hat", "song
  starter"; a genre such as "bass house" or "drum and bass" gives no tag), CamelCase and joined words whose pieces are
  all known ("WarmChords", "timbaleloop", "openhat", "grandpiano"), and negation ("drum_loop_no_kick", "NoKick",
  "without hi hat" keep that tag off). "Key" followed by a note ("Key F#", "RootKey F") is the musical key, not Keys.
  The user's words, renames and removals live in `tag-dictionary.json` in the data folder (Settings, TAGS: EDIT
  WORDS... and RELOAD); when the dictionary changes, the scanner re-reads every name in batches (no audio), keeping
  user tags. In the inspector, right-click a tag to hide an auto tag on that sample (kept off on re-reads, given back
  by clicking its faded chip), and in FIND or the inspector to rename (an existing name merges) or delete a tag across
  the library; renames and deletes also go into the dictionary and into smart collections' filters. Search now splits
  words on punctuation as the index does ("hi-hat", "lo-fi"). On the owner's library (24,356 samples): samples
  without a tag 2,625 -> 540; 578 wrong Kick tags (names saying "no kick") and 164 wrong Keys (a folder "Key F#") gone;
  re-tagging the whole library takes about 2 s. `nuvocrate_cli --tag-names` prints the tags for a list of names, to
  tune the dictionary.
- **Genres and tag groups (2026-12-18, schema v7):** the files' own genre is read from their headers only
  (`nuvo/analysis/TextMetadata.h`: WAV LIST INFO `IGNR`, ID3v2.2-2.4 `TCON` in a WAV `id3 ` chunk, an AIFF `ID3 `
  chunk or an MP3, FLAC and Ogg Vorbis comments; also title, artist and comment), by the scanner after each walk for
  new and changed files and once for older libraries (`samples.genre`; NULL until read). A genre gives auto tags
  ("Organic House / Progressive House" gives both; ID3 codes, "Other" in several languages and makers' names such as
  "Zenhiser Samples" give none), renamed, hidden and re-read like name tags; the inspector shows GENRE. Every tag has
  a group (`tags.grp`): SOUND, ROLE, FEEL, GENRE or OTHER, from the dictionary's built-in list, a genre's origin, or
  the user (right-click a tag, Group; kept in `tag-dictionary.json` under "groups"; a renamed tag keeps its group).
  FIND's tag row has a tray to show one group's chips. On the owner's library: 8,556 of 24,356 files carry a genre
  (Organic House, Melodic Techno, Progressive Trance, Afro House...); the first genre pass read the whole library from
  its drive in about 3.5 minutes in the background. Not done: exclusion chips, tagging several rows at once (the
  results list selects one row), a pack facet.
- **Schema v2:** waveform, features and onsets live in `sample_data`, out of the rows the browser scans. A v1 → v2
  migration is in `LibraryDatabase::migrate` (no v1 library exists outside tests).

### Needs the owner

1. Trademark search for the names, and an IP attorney's look before a commercial release (section 10).
2. A labelled set of your own samples (`path,bpm,key` CSV) for `nuvocrate_cli --benchmark`, the phase 0 accuracy gate.
3. Testing in real DAWs: timing, LISTEN on the master bus, OUTPUT ONLY tracks, bounce, saved projects.
4. The macOS build (AU, signing, notarisation), on a Mac.
5. Moving NuvoDeck and Mode Match onto `libs/nuvo-analysis` (their repos were not changed).
6. A git repository and a GitHub remote, so the CI workflow runs (this folder is not under git).
