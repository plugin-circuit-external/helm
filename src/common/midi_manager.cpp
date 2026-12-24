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

#include "midi_manager.h"
#include "helm_engine.h"
#include "load_save.h"
#include "synth_base.h"

#define PITCH_WHEEL_RESOLUTION 0x3fff
#define MOD_WHEEL_RESOLUTION 127
#define BANK_SELECT_NUMBER 0
#define FOLDER_SELECT_NUMBER 32
#define MOD_WHEEL_CONTROL_NUMBER 1

MidiManager::MidiManager(SynthBase* synth, MidiKeyboardState* keyboard_state,
                         std::map<std::string, String>* gui_state, Listener* listener) :
    synth_(synth), keyboard_state_(keyboard_state), gui_state_(gui_state),
    listener_(listener), current_bank_(-1), current_folder_(-1), current_patch_(-1), armed_value_(nullptr) {
  engine_ = synth_->getEngine();
}

MidiManager::~MidiManager() {
}

void MidiManager::armMidiLearn(std::string name) {
  current_bank_ = -1;
  current_folder_ = -1;
  current_patch_ = -1;
  learned_controller_ = -1;
  armed_value_ = &mopo::Parameters::getDetails(name);
}

void MidiManager::cancelMidiLearn() {
  armed_value_ = nullptr;
}

void MidiManager::clearMidiLearn(const std::string& name) {
  midi_map map = midi_learn_map_;
  for (auto& controls : map)
    controls.second.erase(name);
  setMidiLearnMap(map);
}

void MidiManager::midiInput(int midi_id, mopo::mopo_float value) {
  if (armed_value_)
    learned_controller_ = midi_id;

  auto controls = midi_learn_map_.find(midi_id);
  if (controls != midi_learn_map_.end()) {
    for (auto& control : controls->second) {
      const mopo::ValueDetails* details = control.second;
      mopo::mopo_float percent = value / (mopo::MIDI_SIZE - 1);
      if (details->steps) {
        mopo::mopo_float max_step = details->steps - 1;
        percent = floor(percent * max_step + 0.5) / max_step;
      }

      mopo::mopo_float translated = percent * (details->max - details->min) + details->min;
      listener_->valueChangedThroughMidi(control.first, translated);
    }
  }
}

void MidiManager::setMidiLearnMap(const midi_map& midi_learn_map) {
  midi_map map = midi_learn_map; // allocated and freed outside of the lock
  {
    ScopedLock lock(synth_->getCriticalSection());
    midi_learn_map_.swap(map);
  }
  map_changed_ = true;
}

bool MidiManager::runMainThread() {
  int controller = learned_controller_.exchange(-1);
  const mopo::ValueDetails* details = armed_value_;
  if (controller >= 0 && details) {
    armed_value_ = nullptr;
    midi_map map = midi_learn_map_;
    map[controller][details->name] = details;
    setMidiLearnMap(map);
  }

  int patch = selected_patch_.exchange(-1);
  if (patch >= 0 && listener_)
    listener_->patchSelectedThroughMidi((patch >> 15) - 1, ((patch >> 7) & 0xff) - 1, patch & 0x7f);
  return patch >= 0;
}

bool MidiManager::isMidiMapped(const std::string& name) const {
  for (auto& controls : midi_learn_map_) {
    if (controls.second.count(name))
      return true;
  }
  return false;
}

void MidiManager::processMidiMessage(const MidiMessage& midi_message, int sample_position) {
  if (midi_message.isProgramChange()) {
    current_patch_ = midi_message.getProgramChangeNumber();
    selected_patch_ = ((current_bank_ + 1) << 15) | ((current_folder_ + 1) << 7) | current_patch_;
    return;
  }

  if (midi_message.isNoteOn()) {
    engine_->noteOn(midi_message.getNoteNumber(),
                    midi_message.getVelocity() / (mopo::MIDI_SIZE - 1.0),
                    0, midi_message.getChannel() - 1);
  }
  else if (midi_message.isNoteOff())
    engine_->noteOff(midi_message.getNoteNumber());
  else if (midi_message.isAllNotesOff())
    engine_->allNotesOff();
  else if (midi_message.isSustainPedalOn())
    engine_->sustainOn();
  else if (midi_message.isSustainPedalOff())
    engine_->sustainOff();
  else if (midi_message.isAftertouch()) {
    mopo::mopo_float note = midi_message.getNoteNumber();
    mopo::mopo_float value = (1.0 * midi_message.getAfterTouchValue()) / mopo::MIDI_SIZE;
    engine_->setAftertouch(note, value);
  }
  else if (midi_message.isChannelPressure()) {
    int channel = midi_message.getChannel();
    mopo::mopo_float value = midi_message.getChannelPressureValue() / (mopo::MIDI_SIZE - 1.0f);
    engine_->setChannelAftertouch(channel, value);
  }
  else if (midi_message.isPitchWheel()) {
    double percent = (1.0 * midi_message.getPitchWheelValue()) / PITCH_WHEEL_RESOLUTION;
    double value = 2 * percent - 1.0;
    engine_->setPitchWheel(value, midi_message.getChannel());
  }
  else if (midi_message.isController()) {
    int controller_number = midi_message.getControllerNumber();
    if (controller_number == MOD_WHEEL_CONTROL_NUMBER) {
      double percent = (1.0 * midi_message.getControllerValue()) / MOD_WHEEL_RESOLUTION;
      engine_->setModWheel(percent, midi_message.getChannel());
    }
    else if (controller_number == BANK_SELECT_NUMBER)
      current_bank_ = midi_message.getControllerValue();
    else if (controller_number == FOLDER_SELECT_NUMBER)
      current_folder_ = midi_message.getControllerValue();
    midiInput(midi_message.getControllerNumber(), midi_message.getControllerValue());
  }
}
