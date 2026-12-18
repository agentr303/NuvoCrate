NuvoCrate - macOS (Apple silicon: M1 or later, macOS 11 Big Sur or later)

A library for your own samples, and NuvoCrate Link, a plugin (VST3 and Audio Unit) that plays
them in time and in key with your DAW.

INSTALL
  1. Drag NuvoCrate.app to your Applications folder.
  2. Copy the plugins (Finder: Go > Go to Folder, and paste the folder name):
       NuvoCrate Link.vst3        to  ~/Library/Audio/Plug-Ins/VST3/
       NuvoCrate Link.component   to  ~/Library/Audio/Plug-Ins/Components/
     (Ableton Live, Bitwig, Cubase, Reaper and Studio One use the VST3; Logic Pro and
     GarageBand use the Audio Unit.)
  3. This build is not notarized by Apple yet, so macOS blocks it at first ("can't be opened"
     or "is damaged"). To allow it, open Terminal and run:
       xattr -dr com.apple.quarantine /Applications/NuvoCrate.app
       xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/"NuvoCrate Link.vst3"
       xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/"NuvoCrate Link.component"
     Then restart your DAW (or rescan plugins).
  4. Start NuvoCrate once: after that, the plugin's OPEN APP button can start it for you.

FIRST STEPS
  1. In NuvoCrate, add a folder of samples: SOURCES > + FOLDER, or drop a folder on the
     window. It reads tempo, key and type in the background, what you're looking at first.
  2. In your DAW, put NuvoCrate Link on the MASTER track (Logic: the Stereo Out's audio FX).
     Keep the DAW's plugin delay compensation on.
  3. Click a sample (or use the arrow keys): it plays in your project's tempo and key,
     through the DAW, starting on the next bar. Drag the DRAG handle into your project to
     get the sample as you hear it.

THE SESSION KEY
  DAWs don't tell plugins the project's key, so NuvoCrate Link gets it one of three ways
  (SOURCE in the plugin):
    LISTEN      works the key out from what plays on the master bus (about 6 s to a first guess)
    TRACK NAME  reads a key from the track's name ("Am", "F#m", "8A")
    MANUAL      click the KEY box and type a key (Am, F#m, Eb, A minor, 8A), or right-click
                to pick one
  In the app you can also click SESSION KEY and type a key to pin it. KEY (top right) turns
  key matching off.

LAYERS
  EDIT has four layers, A-D. To record a layer on its own track, put another NuvoCrate
  Link on that track and set ROLE to OUTPUT ONLY and OUTPUT to the layer.

NOTES
  - NuvoCrate never moves, renames or changes your files.
  - The library lives in ~/Library/Application Support/NuvoCrate. Settings > RESCAN NOW looks
    for new, changed and missing files at once (it also runs every 2 minutes).
  - Duplicates lists byte-identical files. Resolve them in Finder (right-click a row >
    Show in Finder); they leave the list at the next scan.
  - Tags come from file and folder names and from the files' own genre. Settings > TAGS >
    EDIT WORDS changes which words become which tags; right-click a tag to rename, hide,
    group or delete it.
  - The macOS build is tested automatically, but not yet in every DAW.

LICENCE
  GNU AGPL-3.0 (LICENSE.txt). Third-party code, fonts and icons: THIRD_PARTY_NOTICES.md and
  the licences folder. Source: https://github.com/agentr303/NuvoCrate
