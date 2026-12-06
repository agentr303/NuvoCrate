# Third-party notices

## Bundled in this repository

### signalsmith-stretch (`third_party/signalsmith/signalsmith-stretch.h`)
Copyright (c) 2022 Geraint Luff / Signalsmith Audio Ltd. MIT License, full text in
[`third_party/signalsmith/LICENSE-signalsmith-stretch.txt`](third_party/signalsmith/LICENSE-signalsmith-stretch.txt).
Used to play loops at the session tempo and key.

### signalsmith-linear (`third_party/signalsmith/signalsmith-linear/`)
Copyright (c) 2025 Signalsmith Audio. MIT License, full text in
[`third_party/signalsmith/signalsmith-linear/LICENSE.txt`](third_party/signalsmith/signalsmith-linear/LICENSE.txt).
Taken from Mode Match, with Mode Match's changes (see its README there).

### SQLite (`third_party/sqlite/`)
The SQLite amalgamation. Public domain (https://sqlite.org/copyright.html). Holds the sample library.

### Inter (`apps/nuvocrate/assets/fonts/`)
Copyright (c) 2016 The Inter Project Authors. SIL Open Font License 1.1, full text in
[`apps/nuvocrate/assets/fonts/OFL-Inter.txt`](apps/nuvocrate/assets/fonts/OFL-Inter.txt). Embedded in the app and the
plugin, as in NuvoDeck.

### Lucide icons (`apps/nuvocrate/src/ui/LookAndFeel.cpp`)
Path data of the Lucide icons `lock`, `lock-open`, `link-horizontal`, `library-big`, `folders`, `bookmark` and `wrench`
(https://lucide.dev). Copyright (c) Lucide Icons and Contributors, ISC License; icons derived from Feather, Copyright
(c) 2013-present Cole Bemis, MIT License. Full text in [`third_party/lucide/LICENSE.txt`](third_party/lucide/LICENSE.txt).

## Shared with the author's other products

### nuvo-analysis (`libs/nuvo-analysis/`)
Tempo, key, energy and pitch detection taken from NuvoDeck (`BpmDetector`, `TransientDetector`, `WarpMap`,
`KeyDetector`, `MusicalKey`, `EnergyScore`, `KeylockEngine`) and Mode Match (`rk::KeyAnalyzer`, `rk::ModeDetector`,
`rk::SpiralAnalyzer`, `rk::KeyTypes`), by the same author, released here under the GNU AGPLv3. See
[CONTRIBUTING.md](CONTRIBUTING.md) for why contributions to this code carry extra terms.

## Used at build time (not bundled)

### JUCE
Fetched by CMake (or reused from a local NuvoDeck checkout), not included in this repository. JUCE is dual-licensed
under AGPLv3 or a commercial JUCE licence (https://juce.com/legal/juce-8-licence/). NuvoCrate is AGPLv3, so it uses
JUCE under JUCE's AGPLv3 option; binaries built from this project are AGPLv3.

### VST3 SDK
Included with JUCE. MIT License (VST3 SDK 3.8+). "VST" is a trademark of Steinberg Media Technologies GmbH.

## Research data

The key-profile weights in the key detectors come from published research:
- C. L. Krumhansl, *Cognitive Foundations of Musical Pitch* (Oxford University Press, 1990): Krumhansl-Kessler
  profiles and the Krumhansl-Schmuckler key-finding algorithm.
- D. Temperley, *The Cognition of Basic Musical Structures* (MIT Press, 2001) and *Music and Probability*
  (MIT Press, 2007): Temperley key profiles.

## Trademarks

"Camelot" is a trademark of Mixed In Key LLC. NuvoCrate shows Camelot-style key codes descriptively and is not
affiliated with or endorsed by Mixed In Key LLC. Other names are the trademarks of their respective owners.
