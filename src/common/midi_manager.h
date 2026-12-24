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

#ifndef MIDI_MANAGER_H
#define MIDI_MANAGER_H

#include "JuceHeader.h"
#include "common.h"
#include "helm_common.h"
#include <atomic>
#include <string>
#include <map>

class SynthBase;

namespace mopo {
  class HelmEngine;
} // namespace mopo

class MidiManager {
  public:
    typedef std::map<int, std::map<std::string, const mopo::ValueDetails*>> midi_map;

    class Listener {
      public:
        virtual ~Listener() { }
        virtual void valueChangedThroughMidi(const std::string& name,
                                             mopo::mopo_float value) = 0;
        // Main thread. Negative numbers: none selected.
        virtual void patchSelectedThroughMidi(int bank, int folder, int patch) = 0;
    };

    MidiManager(SynthBase* synth, MidiKeyboardState* keyboard_state,
                std::map<std::string, String>* gui_state, Listener* listener = nullptr);
    virtual ~MidiManager();

    void armMidiLearn(std::string name);
    void cancelMidiLearn();
    void clearMidiLearn(const std::string& name);
    void midiInput(int control, mopo::mopo_float value);
    void processMidiMessage(const MidiMessage &midi_message, int sample_position = 0);
    bool isMidiMapped(const std::string& name) const;

    // Main thread: the audio thread leaves learning a controller and loading a patch to it.
    bool needsMainThread() const { return learned_controller_ >= 0 || selected_patch_ >= 0; }
    bool runMainThread(); // returns whether the state has changed
    bool takeMapChanged() { return std::exchange(map_changed_, false); }

    midi_map getMidiLearnMap() { return midi_learn_map_; }
    void setMidiLearnMap(const midi_map& midi_learn_map);

  protected:
    SynthBase* synth_;
    mopo::HelmEngine* engine_;
    MidiKeyboardState* keyboard_state_;
    std::map<std::string, String>* gui_state_;
    Listener* listener_;
    int current_bank_;
    int current_folder_;
    int current_patch_;

    std::atomic<const mopo::ValueDetails*> armed_value_;
    std::atomic<int> learned_controller_ { -1 };
    std::atomic<int> selected_patch_ { -1 }; // 7 bits patch, 8 bits folder + 1, 8 bits bank + 1
    midi_map midi_learn_map_; // the audio thread reads it: only to be changed under its lock
    bool map_changed_ = false;
};

#endif // MIDI_MANAGER_H
