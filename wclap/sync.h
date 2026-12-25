/*
    What the editor (ui.wasm) and the engine (module.wasm) exchange beside parameters and whole states. Both sides hold a
    complete HelmPlugin. The editor's never plays: it is what the editor edits and reads.

        edit      UI -> module   JSON: [[command, argument, ...], ...], see applyEdits()
        status    module -> UI   Status, then the values of getDisplayed() (one float each)
        scope     module -> UI   the oscilloscope's memory
        learned   module -> UI   JSON: [[controller, parameter], ...]
        file      both           a file of the user's folder (settings and patches), see wclap_juce/file_sync.h
        filesDone module -> UI   all of the user's files were sent
*/

#pragma once

#include "helm_plugin.h"
#include "load_save.h"
#include "peak_meter.h"
#include "FactoryPatches.h"

#include <wclap_juce/file_sync.h>
#include <wclap_juce/protocol.h>

namespace helm_sync {

enum Frame : uint8_t {
  kEdit = juce::webclap::protocol::firstPluginType,
  kStatus,
  kScope,
  kLearned,
  kFile,
  kFilesDone
};

struct Status {
  float beats_per_second = 0.0f;
  float peak_left = 0.0f;
  float peak_right = 0.0f;
  uint32_t notes[4] = {}; // held, one bit each
};

constexpr int kScopeSize = 2 * mopo::MEMORY_RESOLUTION;

/** What envelopes, LFOs, the step sequencer and modulated knobs show. The same order on both sides. */
inline std::vector<mopo::Output*> getDisplayed(HelmPlugin& synth) {
  std::vector<mopo::Output*> outputs;
  mopo::HelmEngine* engine = synth.getEngine();
  for (auto* map : { &engine->getModulationSources(), &engine->getMonoModulations(), &engine->getPolyModulations() }) {
    for (auto& output : *map)
      outputs.push_back(output.second);
  }
  return outputs;
}

inline juce::var getMidiMap(HelmPlugin& synth) {
  Array<var> result;
  for (auto& controller : synth.getMidiManager()->getMidiLearnMap()) {
    for (auto& parameter : controller.second)
      result.add(Array<var>{ controller.first, String(parameter.first) });
  }
  return result;
}

inline void setMidiMap(HelmPlugin& synth, const juce::var& map) {
  MidiManager::midi_map result;
  if (const Array<var>* entries = map.getArray()) {
    for (const var& entry : *entries) {
      std::string name = entry[1].toString().toStdString();
      if (mopo::Parameters::isParameter(name))
        result[entry[0]][name] = &mopo::Parameters::getDetails(name);
    }
  }
  synth.getMidiManager()->setMidiLearnMap(result);
}

/** On the engine's side, main thread. Returns whether the state has changed. */
inline bool applyEdits(HelmPlugin& synth, const juce::var& edits) {
  const Array<var>* list = edits.getArray();
  if (list == nullptr)
    return false;

  bool changed = false;
  for (const var& edit : *list) {
    if (!edit.isArray() || edit.size() < 2)
      continue;
    String command = edit[0].toString();
    std::string argument = edit[1].toString().toStdString();

    if (command == "modulation" && edit.size() == 4) {
      double amount = edit[3];
      if (std::isfinite(amount))
        synth.changeModulationAmount(argument, edit[2].toString().toStdString(), amount);
      changed = true;
    }
    else if (command == "info" && edit.size() == 4) {
      synth.setPatchName(edit[1].toString());
      synth.setFolderName(edit[2].toString());
      synth.setAuthor(edit[3].toString());
      changed = true;
    }
    else if (command == "midi_learn_arm" && mopo::Parameters::isParameter(argument))
      synth.armMidiLearn(argument);
    else if (command == "midi_learn_cancel")
      synth.cancelMidiLearn();
    else if (command == "midi_learn_clear")
      synth.clearMidiLearn(argument);
  }
  return changed;
}

//==============================================================================
/** The original's patches, in a zip file: "Factory Presets/<folder>/<patch>.helm". */
inline std::unique_ptr<ZipFile> openFactoryPatches() {
  return std::make_unique<ZipFile>(new MemoryInputStream(FactoryPatches::patches_zip, FactoryPatches::patches_zipSize, false), true);
}

} // namespace helm_sync
