/* Copyright 2013-2017 Matt Tytel
 *
 * helm is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * helm is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with helm.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "synth_base.h"

#include "load_save.h"
#if !HEADLESS
#include "file_dialog.h"
#include "synth_gui_interface.h"
#endif
#include "utils.h"

#define OUTPUT_WINDOW_MIN_NOTE 16.0

SynthBase::SynthBase() {
  controls_ = engine_.getControls();
  for (auto& control : controls_)
    shared_values_[control.first] = std::make_unique<mopo::SharedValue>(control.second);

  keyboard_state_ = std::make_unique<MidiKeyboardState>();
  midi_manager_ = std::make_unique<MidiManager>(this, keyboard_state_.get(), &save_info_, this);

  last_played_note_ = 0.0;
  last_num_pressed_ = 0;
  memset(output_memory_, 0, 2 * mopo::MEMORY_RESOLUTION * sizeof(float));
  memset(output_memory_write_, 0, 2 * mopo::MEMORY_RESOLUTION * sizeof(float));
  memory_reset_period_ = mopo::MEMORY_RESOLUTION;
  memory_input_offset_ = 0;
  memory_index_ = 0;

}

void SynthBase::valueChanged(const std::string& name, mopo::mopo_float value) {
  shared_values_.at(name)->set(value);
}

void SynthBase::valueChangedInternal(const std::string& name, mopo::mopo_float value) {
  valueChanged(name, value);
  setValueNotifyHost(name, value);
}

void SynthBase::valueChangedThroughMidi(const std::string& name, mopo::mopo_float value) {
  valueChanged(name, value);
  setValueNotifyHost(name, value);
}

void SynthBase::valueChangedExternal(const std::string& name, mopo::mopo_float value) {
  valueChanged(name, value);
#if !HEADLESS
  SynthGuiInterface* gui_interface = getGuiInterface();
  if (gui_interface) {
    gui_interface->updateGuiControl(name, value);
    gui_interface->notifyChange();
  }
#endif
}

void SynthBase::changeModulationAmount(const std::string& source,
                                       const std::string& destination,
                                       mopo::mopo_float amount) {
  mopo::ModulationConnection* connection = getConnection(source, destination);
  if (connection == nullptr && amount != 0.0)
    connection = canModulate(source, destination) ? modulation_bank_.get(source, destination) : nullptr;

  if (connection)
    setModulationAmount(connection, amount);
  if (on_modulation)
    on_modulation(source, destination, amount);
}

mopo::ModulationConnection* SynthBase::getConnection(const std::string& source,
                                                     const std::string& destination) {
  for (mopo::ModulationConnection* connection : mod_connections_) {
    if (connection->source == source && connection->destination == destination)
      return connection;
  }
  return nullptr;
}

SynthBase::RoutingBatch::RoutingBatch(SynthBase& s) : synth(s) {
  synth.getCriticalSection().enter();
  synth.num_routing_batches_++;
}

SynthBase::RoutingBatch::~RoutingBatch() {
  if (--synth.num_routing_batches_ == 0) {
#if HEADLESS
    synth.engine_.updateRouting();
#endif
    synth.allocateStutter();
  }
  synth.getCriticalSection().exit();
}

void SynthBase::setModulationAmount(mopo::ModulationConnection* connection,
                                    mopo::mopo_float amount) {
  bool connected = mod_connections_.count(connection);
  if (amount != 0.0 && connected) {
    connection->shared_amount.set(amount);
    return;
  }
  if (amount == 0.0 && !connected)
    return;

  // Changing the graph allocates, so it doesn't happen on the audio thread, which is silent if it comes by meanwhile.
  RoutingBatch batch(*this);
  connection->shared_amount.set(amount);
  connection->shared_amount.apply();
#if HEADLESS
  if (amount == 0.0)
    engine_.disconnectModulation(connection);
  else
    engine_.connectModulation(connection);
#endif

  if (amount == 0.0) {
    mod_connections_.erase(connection);
    modulation_bank_.recycle(connection);
  }
  else
    mod_connections_.insert(connection);
}

void SynthBase::disconnectModulation(mopo::ModulationConnection* connection) {
  std::string source = connection->source, destination = connection->destination;
  setModulationAmount(connection, 0.0);
  if (on_modulation)
    on_modulation(source, destination, 0.0);
}

void SynthBase::clearModulations() {
  RoutingBatch batch(*this);
  while (mod_connections_.size())
    setModulationAmount(*mod_connections_.begin(), 0.0);
}

bool SynthBase::canModulate(const std::string& source, const std::string& destination) {
  return engine_.getModulationSource(source) && engine_.getMonoModulationSwitch(destination) &&
         engine_.getMonoModulationDestination(destination);
}

bool SynthBase::needsMainThread() {
  return midi_manager_->needsMainThread() || (!stutter_allocated_ && shared_values_.at("stutter_on")->get() != 0.0);
}

void SynthBase::allocateStutter() {
#if HEADLESS
  if (!stutter_allocated_ && getSharedValue("stutter_on") != 0.0) {
    stutter_allocated_ = true;
    engine_.allocateMemory();
  }
#endif
}

bool SynthBase::runMainThread() {
  allocateStutter();
  return midi_manager_->runMainThread();
}

int SynthBase::getNumModulations(const std::string& destination) {
  int connections = 0;
  for (mopo::ModulationConnection* connection : mod_connections_) {
    if (connection->destination == destination)
      connections++;
  }
  return connections;
}

std::vector<mopo::ModulationConnection*>
SynthBase::getSourceConnections(const std::string& source) {
  std::vector<mopo::ModulationConnection*> connections;
  for (mopo::ModulationConnection* connection : mod_connections_) {
    if (connection->source == source)
      connections.push_back(connection);
  }
  return connections;
}

std::vector<mopo::ModulationConnection*>
SynthBase::getDestinationConnections(const std::string& destination) {
  std::vector<mopo::ModulationConnection*> connections;
  for (mopo::ModulationConnection* connection : mod_connections_) {
    if (connection->destination == destination)
      connections.push_back(connection);
  }
  return connections;
}

mopo::Output* SynthBase::getModSource(const std::string& name) {
  return engine_.getModulationSource(name);
}

var SynthBase::saveToVar(String author) {
  save_info_["author"] = author;
  return LoadSave::stateToVar(this, save_info_);
}

void SynthBase::loadInitPatch() {
  RoutingBatch batch(*this);
  LoadSave::initSynth(this, save_info_);
  loaded_ = true;
}

void SynthBase::loadFromVar(juce::var state) {
  RoutingBatch batch(*this);
  LoadSave::varToState(this, save_info_, state);
  loaded_ = true;
}

bool SynthBase::loadFromFile(File patch) {
  var parsed_json_state;
  if (patch.exists() && JSON::parse(patch.loadFileAsString(), parsed_json_state).wasOk()) {
    active_file_ = patch;
    File parent = patch.getParentDirectory();
    loadFromVar(parsed_json_state);
    setFolderName(parent.getFileNameWithoutExtension());
    setPatchName(patch.getFileNameWithoutExtension());

#if !HEADLESS
    SynthGuiInterface* gui_interface = getGuiInterface();
    if (gui_interface) {
      gui_interface->updateFullGui();
      gui_interface->notifyFresh();
    }
#endif

    return true;
  }
  return false;
}

void SynthBase::exportToFile(Component* owner) {
#if !HEADLESS
  String name = save_info_["patch_name"].isEmpty() ? TRANS("init") : save_info_["patch_name"];
  File suggestion = LoadSave::getChild(File::getSpecialLocation(File::userHomeDirectory), name);
  // A download: the patch keeps its name and place.
  browseForFileToSave(owner, "Export Patch", suggestion, mopo::PATCH_EXTENSION, [this](const File& file) {
    file.replaceWithText(JSON::toString(saveToVar(save_info_["author"])));
  });
#endif
}

bool SynthBase::saveToFile(File patch) {
  if (patch.getFileExtension() != String(mopo::PATCH_EXTENSION))
    patch = LoadSave::getChild(patch.getParentDirectory(), patch.getFileNameWithoutExtension() + "." + mopo::PATCH_EXTENSION);

  File parent = patch.getParentDirectory();
  setFolderName(parent.getFileNameWithoutExtension());
  setPatchName(patch.getFileNameWithoutExtension());

#if !HEADLESS
  SynthGuiInterface* gui_interface = getGuiInterface();
  if (gui_interface) {
    gui_interface->updateFullGui();
    gui_interface->notifyFresh();
  }
#endif

  if (patch.replaceWithText(JSON::toString(saveToVar(save_info_["author"])))) {
    active_file_ = patch;
    return true;
  }
  return false;
}

bool SynthBase::saveToActiveFile() {
  if (!active_file_.exists() || !active_file_.hasWriteAccess())
    return false;

  return saveToFile(active_file_);
}

void SynthBase::processAudio(AudioSampleBuffer* buffer, int channels, int samples, int offset) {
  mopo::utils::enableDenormalFlushing(true);

  if (engine_.getBufferSize() != samples)
    engine_.setBufferSize(samples);

  engine_.process();

  const mopo::mopo_float* engine_output_left = engine_.output(0)->buffer;
  const mopo::mopo_float* engine_output_right = engine_.output(1)->buffer;
  for (int channel = 0; channel < channels; ++channel) {
    float* channelData = buffer->getWritePointer(channel, offset);
    const mopo::mopo_float* synth_output = (channel % 2) ? engine_output_right : engine_output_left;

    VECTORIZE_LOOP
    for (int i = 0; i < samples; ++i) {
      channelData[i] = synth_output[i];
      MOPO_ASSERT(std::isfinite(synth_output[i]));
    }
  }

  updateMemoryOutput(samples, engine_output_left, engine_output_right);
}

void SynthBase::processMidi(MidiBuffer& midi_messages, int start_sample, int end_sample) {
  bool process_all = end_sample == 0;
  for (const auto event : midi_messages) {
    if (process_all || (event.samplePosition >= start_sample && event.samplePosition < end_sample))
      midi_manager_->processMidiMessage(event.getMessage(), event.samplePosition - start_sample);
  }
}

void SynthBase::processControlChanges() {
  for (auto& value : shared_values_)
    value.second->apply();
}

void SynthBase::processModulationChanges() {
  engine_.applyModulationAmounts();
}

void SynthBase::updateMemoryOutput(int samples, const mopo::mopo_float* left,
                                                const mopo::mopo_float* right) {
  mopo::mopo_float last_played = std::max(engine_.getLastActiveNote(), OUTPUT_WINDOW_MIN_NOTE);
  int num_pressed = engine_.getPressedNotes().size();
  int output_inc = std::max<int>(1, engine_.getSampleRate() / mopo::MEMORY_SAMPLE_RATE);

  if (last_played && (last_played_note_ != last_played || num_pressed > last_num_pressed_)) {
    last_played_note_ = last_played;
    
    mopo::mopo_float frequency = mopo::utils::midiNoteToFrequency(last_played_note_);
    mopo::mopo_float period = engine_.getSampleRate() / frequency;
    int window_length = output_inc * mopo::MEMORY_RESOLUTION;

    memory_reset_period_ = period;
    while (memory_reset_period_ < window_length)
      memory_reset_period_ += memory_reset_period_;

    memory_reset_period_ = std::min(memory_reset_period_, 2.0 * window_length);
    memory_index_ = 0;
    mopo::utils::copyBufferf(output_memory_, output_memory_write_, 2 * mopo::MEMORY_RESOLUTION);
  }
  last_num_pressed_ = num_pressed;

  for (; memory_input_offset_ < samples; memory_input_offset_ += output_inc) {
    int input_index = mopo::utils::iclamp(memory_input_offset_, 0, samples);
    memory_index_ = mopo::utils::iclamp(memory_index_, 0, 2 * mopo::MEMORY_RESOLUTION - 1);
    MOPO_ASSERT(input_index >= 0);
    MOPO_ASSERT(input_index < samples);
    MOPO_ASSERT(memory_index_ >= 0);
    MOPO_ASSERT(memory_index_ < 2 * mopo::MEMORY_RESOLUTION);
    output_memory_write_[memory_index_++] = (left[input_index] + right[input_index]) / 2.0;

    if (memory_index_ * output_inc >= memory_reset_period_) {
      memory_input_offset_ += memory_reset_period_ - memory_index_ * output_inc;
      memory_index_ = 0;
      mopo::utils::copyBufferf(output_memory_, output_memory_write_, 2 * mopo::MEMORY_RESOLUTION);
    }
  }

  memory_input_offset_ -= samples;
}

void SynthBase::armMidiLearn(const std::string& name) {
  if (on_command)
    on_command("midi_learn_arm", name);
  midi_manager_->armMidiLearn(name);
}

void SynthBase::cancelMidiLearn() {
  if (on_command)
    on_command("midi_learn_cancel", "");
  midi_manager_->cancelMidiLearn();
}

void SynthBase::clearMidiLearn(const std::string& name) {
  if (on_command)
    on_command("midi_learn_clear", name);
  midi_manager_->clearMidiLearn(name);
}

bool SynthBase::isMidiMapped(const std::string& name) {
  return midi_manager_->isMidiMapped(name);
}

void SynthBase::setAuthor(String author) {
  save_info_["author"] = author;
}

void SynthBase::setPatchName(String patch_name) {
  save_info_["patch_name"] = patch_name;
}

void SynthBase::setFolderName(String folder_name) {
  save_info_["folder_name"] = folder_name;
}

String SynthBase::getAuthor() {
  return save_info_["author"];
}

String SynthBase::getPatchName() {
  return save_info_["patch_name"];
}

String SynthBase::getFolderName() {
  return save_info_["folder_name"];
}
