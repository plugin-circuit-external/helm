# Helm

A WCLAP port of [Helm](https://github.com/mtytel/helm) by Matt Tytel (GPL-3.0, default branch at abdedd5, version 0.9.0). It is
not an official build.

Build: `scripts/build-port.sh ../helm` in `circuit-forge`.

## What works

`check-port.sh` passes. Tried by script in the kit's test page, in Chromium at pixel density 1 and 2:

- the original editor in OpenGL, level meter, oscilloscope, envelope and LFO positions
- patch browser with all factory patches, search, saving a patch and finding it after the page was reopened
- modulation: choosing a source, setting amounts, the rings around the knobs
- exporting and importing patches and banks
- MIDI learn, patches chosen by bank select and program change, stutter, arpeggiator

The sound is the original's: all 274 factory patches, rendered natively for Intel by the original engine and by this one, are
identical to the bit.

## What doesn't

- Whether saved patches survive a restart depends on the host giving the plugin a folder. In the test page they live in memory.
- The standalone's computer keyboard, audio settings and MIDI inputs are not there. The host has them.

Not tested: MPE, the page in a native host, long sessions.

## What was changed

Two modules: `module.wasm` plays, `ui.wasm` holds a second synth that is only edited and shown. `wclap/sync.h` lists what they
exchange beside parameters. In `mopo/` and `src/`:

- **Real time:** the audio thread no longer allocates, posts messages, loads patches or uses files. Connecting a modulation and
  getting the stutter's memory happen on the main thread (`updateRouting`, `allocateMemory`), values arrive as atomics
  (`SharedValue`), MIDI learn and program changes are handed over (`midi_manager`), the arpeggiator has no map any more.
- **JUCE 8 instead of the bundled JUCE:** asynchronous file dialogs, displays, playhead.
- **Importing a bank** never replaces a patch: one with the name of another patch gets a free name, like "Lead 2".
- **Left out:** the page that asks for money and the check for updates, which talk to the original's server.
- **Bugs of the original:** the sub oscillator's phase only wrapped on Intel (`fixed_point_oscillator`), uninitialised
  pointers (`helm_voice_handler`), crashes with damaged states, and any number in them reached the sound
  (`load_save`), parameter texts of the current value instead of
  the one asked for (`value_bridge`), banks, folders and patches whose name starts with `~` were lost (`LoadSave::getChild`).

## Licences in the source tree

- 269 factory patches are CC BY 4.0, five by Cris Owl Alvarez GPL-3.0. Each names its author and licence, except one
  without an author.
- Roboto and Droid Sans Mono are Apache 2.0.
- The bundled JUCE and VST SDK aren't used.
