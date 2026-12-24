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

#ifndef SYNTH_BASE_H
#define SYNTH_BASE_H

#include "JuceHeader.h"

#include <atomic>
#include <functional>
#include <memory>

#include "helm_common.h"
#include "helm_engine.h"
#include "memory.h"
#include "midi_manager.h"
#include <string>

class SynthGuiInterface;

class SynthBase : public MidiManager::Listener {
  public:
    SynthBase();
    virtual ~SynthBase() { }

    void valueChanged(const std::string& name, mopo::mopo_float value);
    void valueChangedThroughMidi(const std::string& name, mopo::mopo_float value) override;
    void valueChangedExternal(const std::string& name, mopo::mopo_float value);
    void valueChangedInternal(const std::string& name, mopo::mopo_float value);
    void changeModulationAmount(const std::string& source, const std::string& destination,
                               mopo::mopo_float amount);
    void setModulationAmount(mopo::ModulationConnection* connection, mopo::mopo_float amount);
    void disconnectModulation(mopo::ModulationConnection* connection);
    void clearModulations();
    bool canModulate(const std::string& source, const std::string& destination);

    // Main thread. What a control has been set to, which the engine may not have seen yet.
    mopo::mopo_float getSharedValue(const std::string& name) { return shared_values_.at(name)->get(); }

    // Main thread, whenever it runs: what the audio thread leaves to it. Returns whether the state has changed.
    bool runMainThread();
    bool needsMainThread();

    // Whether a patch was loaded since the last call.
    bool takeLoaded() { return std::exchange(loaded_, false); }

    // What the editor does beside changing controls and loading patches: it has no sounding engine of its own.
    std::function<void(const std::string& source, const std::string& destination, mopo::mopo_float amount)> on_modulation;
    std::function<void(const std::string& command, const std::string& argument)> on_command;
    int getNumModulations(const std::string& destination);
    std::set<mopo::ModulationConnection*> getModulationConnections() { return mod_connections_; }
    std::vector<mopo::ModulationConnection*> getSourceConnections(const std::string& source);
    std::vector<mopo::ModulationConnection*> getDestinationConnections(
        const std::string& destination);
  
    mopo::Output* getModSource(const std::string& name);

    void loadInitPatch();
    bool loadFromFile(File patch);
    void exportToFile(Component* owner, std::function<void()> done);
    bool saveToFile(File patch);
    bool saveToActiveFile();
    File getActiveFile() { return active_file_; }

    virtual void beginChangeGesture(const std::string& name) { }
    virtual void endChangeGesture(const std::string& name) { }
    virtual void setValueNotifyHost(const std::string& name, mopo::mopo_float value) { }

    virtual const CriticalSection& getCriticalSection() = 0;

    void armMidiLearn(const std::string& name);
    void cancelMidiLearn();
    void clearMidiLearn(const std::string& name);
    bool isMidiMapped(const std::string& name);

    void setAuthor(String author);
    void setPatchName(String patch_name);
    void setFolderName(String folder_name);
    String getAuthor();
    String getPatchName();
    String getFolderName();

    mopo::control_map& getControls() { return controls_; }
    mopo::HelmEngine* getEngine() { return &engine_; }
    MidiKeyboardState* getKeyboardState() { return keyboard_state_.get(); }
    MidiManager* getMidiManager() { return midi_manager_.get(); }
    const float* getOutputMemory() { return output_memory_; }
    mopo::ModulationConnectionBank& getModulationBank() { return modulation_bank_; }

  protected:
    virtual SynthGuiInterface* getGuiInterface() = 0;
    var saveToVar(String author);
    void loadFromVar(var state);
    mopo::ModulationConnection* getConnection(const std::string& source,
                                              const std::string& destination);

    void processAudio(AudioSampleBuffer* buffer, int channels, int samples, int offset);
    void processMidi(MidiBuffer& buffer, int start_sample = 0, int end_sample = 0);
    void processControlChanges();
    void processModulationChanges();
    void updateMemoryOutput(int samples, const mopo::mopo_float* left,
                                         const mopo::mopo_float* right);

    mopo::ModulationConnectionBank modulation_bank_;
    mopo::HelmEngine engine_;
    std::unique_ptr<MidiManager> midi_manager_;
    std::unique_ptr<MidiKeyboardState> keyboard_state_;

    File active_file_;
    float output_memory_[2 * mopo::MEMORY_RESOLUTION];
    float output_memory_write_[2 * mopo::MEMORY_RESOLUTION];
    mopo::mopo_float last_played_note_;
    int last_num_pressed_;
    mopo::mopo_float memory_reset_period_;
    mopo::mopo_float memory_input_offset_;
    int memory_index_;

    std::map<std::string, String> save_info_;
    mopo::control_map controls_;
    std::set<mopo::ModulationConnection*> mod_connections_;
    std::map<std::string, std::unique_ptr<mopo::SharedValue>> shared_values_;
    void allocateStutter();
    bool stutter_allocated_ = false;
    bool loaded_ = false;
    int num_routing_batches_ = 0; // main thread

    // While one lives, changed routing is cloned for the voices only once, at the end.
    struct RoutingBatch {
      explicit RoutingBatch(SynthBase& synth);
      ~RoutingBatch();
      SynthBase& synth;
    };
};

#endif // SYNTH_BASE_H
