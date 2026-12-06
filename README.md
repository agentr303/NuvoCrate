# NuvoCrate

A library for your own samples, in NuvoDeck's look. It finds your loops and one-shots, reads their tempo, key and
root note, and plays them in time and in key with your DAW through **NuvoCrate Link**, a small VST3 that sends the
DAW's tempo, transport and session key to the app and brings the app's audio back into the DAW.

There is no store and no account: NuvoCrate only reads the folders you give it, and never moves, renames or changes
a file.

The design is in [NUVOCRATE_PLAN.md](NUVOCRATE_PLAN.md) and [NUVOCRATE_MOCKUP.html](NUVOCRATE_MOCKUP.html).
Download the Windows build from [Releases](https://github.com/agentr303/NuvoCrate/releases).

![BROWSE: sources, find and filters, results, preview, inspector](docs/images/browse.png)

![EDIT: four layers, each with slice mutes, level and pan](docs/images/edit.png)

| NuvoCrate Link, linked as the session | Not linked: passing audio through |
|---|---|
| ![NuvoCrate Link, linked](docs/images/link-session.png) | ![NuvoCrate Link, app not running](docs/images/link-off.png) |

## What is here

| Path | What |
|---|---|
| `libs/nuvo-analysis/` | Tempo, key, root, energy and similarity readings for samples, from NuvoDeck's and Mode Match's detectors; the playback render (stretch and pitch). |
| `apps/nuvocrate/src/core/` | The library database (SQLite, FTS5), the scanner and analysis pool, the players, the Link server, the session. No UI. |
| `apps/nuvocrate/src/ui/` | The app's screens: BROWSE (sources, find, results, preview, inspector) and EDIT (layers A-D). |
| `plugins/link/` | NuvoCrate Link, the VST3. |
| `shared/include/nuvocrate/` | What the app and the plugin share: the control protocol and the shared-memory audio ring. |
| `tools/` | `nuvocrate_cli` (analyse files, score a labelled set) and the plugin UI renderer. |
| `tests/` | The test programs. |

## Build (Windows)

Visual Studio 2026 (or 2022) and CMake 3.25+. JUCE is fetched by CMake, or reused from `C:/Dev/NuvoDeck` when it is
there.

```
cmake -S . -B build -DNC_BUILD_APP=ON -DNC_BUILD_LINK=ON
cmake --build build --config Release --parallel 16
```

- App: `build/apps/nuvocrate/NuvoCrate_artefacts/Release/NuvoCrate.exe`
- Plugin: `build/plugins/link/NuvoCrateLink_artefacts/Release/VST3/NuvoCrate Link.vst3`. Copy it to
  `C:\Program Files\Common Files\VST3\`.

## Use

1. Start NuvoCrate and add a folder of samples (SOURCES, + FOLDER, or drop a folder on the window). It analyses in
   the background, what you're looking at first.
2. Put NuvoCrate Link on your DAW's master bus. It becomes the SESSION: the app follows the DAW's tempo and
   transport, and LISTEN works the session key out from what plays (or set it from the track name, or by hand).
3. Click a sample, or move with the arrow keys: it plays in time and in key, through the DAW. DRAG puts it, as you
   hear it, into your project.
4. For layers on their own tracks, put another NuvoCrate Link on a track, set ROLE to OUTPUT ONLY and OUTPUT to A-D.

## Tests

```
build/tests/NuvoAnalysisTests_artefacts/Release/NuvoAnalysisTests.exe
build/tests/NuvoCrateCoreTests_artefacts/Release/NuvoCrateCoreTests.exe
build/tests/NuvoCrateLinkPluginTests_artefacts/Release/NuvoCrateLinkPluginTests.exe
build/tests/ModeMatchSuiteOnNuvoAnalysis_artefacts/Release/ModeMatchSuiteOnNuvoAnalysis.exe   (when C:/Dev/ModeMatch is there)
```

`NuvoCrate.exe --snapshot out.png [--edit]` draws the window with a generated demo library, and
`nc_render_link_ui.exe <folder>` draws the plugin, for checking the UI without a screen or a DAW.

`nuvocrate_cli --analyze <file or folder> [--json]` prints the readings; `nuvocrate_cli --benchmark labels.csv`
(`path,bpm,key` per line) scores them against your own labels.

## Licence

GNU AGPLv3 ([LICENSE](LICENSE)). Third-party code and fonts: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Contributions: [CONTRIBUTING.md](CONTRIBUTING.md).
