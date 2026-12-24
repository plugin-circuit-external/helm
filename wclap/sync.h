/*
    What the editor (ui.wasm) and the engine (module.wasm) exchange beside parameters and whole states. Both sides hold a
    complete HelmPlugin. The editor's never plays: it is what the editor edits and reads.

        edit      UI -> module   JSON: [[command, argument, ...], ...], see applyEdits()
        status    module -> UI   Status, then the values of getDisplayed() (one float each)
        scope     module -> UI   the oscilloscope's memory
        learned   module -> UI   JSON: [[controller, parameter], ...]
        file      both           a file of the user's folder: u32 path length, path, contents. Empty contents delete it.
        filesDone module -> UI   all of the user's files were sent
*/

#pragma once

#include "helm_plugin.h"
#include "load_save.h"
#include "peak_meter.h"
#include "FactoryPatches.h"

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

/** Keeps the user's folder (settings and patches) the same on both sides: the editor's file system lasts as long as its
    page, the module's is on disk if the host gives it one. */
class FileSync {
  public:
    using Send = std::function<void(const std::vector<uint8_t>&)>;
    using Entry = std::pair<int64, int64>; // size, time

    static File getRoot() { return LoadSave::getDataDirectory(); }

    /** What is there now comes with the plugin and is not the user's, unless it changes. */
    void setShipped() {
      shipped_.clear();
      shipped_ = list();
    }

    /** Every file of the user, by its path in the folder. */
    std::map<std::string, Entry> list() const {
      std::map<std::string, Entry> files;
      for (const auto& found : RangedDirectoryIterator(getRoot(), true, "*", File::findFiles)) {
        File file = found.getFile();
        std::string path = file.getRelativePathFrom(getRoot()).toStdString();
        Entry entry = { found.getFileSize(), found.getModificationTime().toMilliseconds() };
        auto shipped = shipped_.find(path);
        if (shipped == shipped_.end() || shipped->second != entry)
          files[path] = entry;
      }
      for (auto& kept : kept_)
        files[kept.first] = {};
      return files;
    }

    MemoryBlock load(const std::string& path) const {
      auto kept = kept_.find(path);
      if (kept != kept_.end())
        return kept->second;
      MemoryBlock contents;
      getRoot().getChildFile(String(path)).loadFileAsData(contents);
      return contents;
    }

    /** Sends files until about max_bytes have gone out. Returns whether that was all. */
    bool sendChanges(const Send& send, size_t max_bytes) {
      std::map<std::string, Entry> now = list();
      size_t sent = 0;
      for (auto& [path, entry] : now) {
        auto known = known_.find(path);
        if (known != known_.end() && known->second == entry)
          continue;
        if (sent > max_bytes)
          return false;

        MemoryBlock contents = load(path);
        sendFile(send, path, contents);
        sent += contents.getSize();
        known_[path] = entry;
      }

      for (auto it = known_.begin(); it != known_.end();) {
        if (now.count(it->first) == 0) {
          sendFile(send, it->first, {});
          it = known_.erase(it);
        }
        else
          ++it;
      }
      return true;
    }

    /** Everything counts as unsent again. */
    void forget() { known_.clear(); }

    void receive(const uint8_t* data, size_t size) {
      juce::webclap::protocol::Reader reader(data, size);
      uint32_t length = reader.get<uint32_t>();
      if (!reader.ok || !reader.has(length))
        return;

      std::string path(reinterpret_cast<const char*>(reader.p), length);
      File file = getRoot().getChildFile(String(path));
      if (!file.isAChildOf(getRoot()))
        return;

      const uint8_t* contents = reader.p + length;
      size_t contents_size = static_cast<size_t>(reader.end - contents);
      if (contents_size == 0) {
        file.deleteFile();
        kept_.erase(path);
        known_.erase(path);
        return;
      }

      file.getParentDirectory().createDirectory();
      if (file.replaceWithData(contents, contents_size))
        known_[path] = { file.getSize(), file.getLastModificationTime().toMilliseconds() };
      else {
        kept_[path] = MemoryBlock(contents, contents_size); // a host without files: for as long as the plugin lives
        known_[path] = {};
      }
    }

  private:
    static void sendFile(const Send& send, const std::string& path, const MemoryBlock& contents) {
      std::vector<uint8_t> payload(sizeof(uint32_t));
      uint32_t length = static_cast<uint32_t>(path.size());
      std::memcpy(payload.data(), &length, sizeof(length));
      payload.insert(payload.end(), path.begin(), path.end());
      const uint8_t* bytes = static_cast<const uint8_t*>(contents.getData());
      payload.insert(payload.end(), bytes, bytes + contents.getSize());
      send(payload);
    }

    std::map<std::string, Entry> known_, shipped_;
    std::map<std::string, MemoryBlock> kept_;
};

} // namespace helm_sync
