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

#include "helm_plugin.h"
#include "helm_common.h"
#if !HEADLESS
#include "helm_editor.h"
#endif
#include "load_save.h"

#define PITCH_WHEEL_RESOLUTION 0x3fff
#define MAX_BUFFER_PROCESS 256

HelmPlugin::HelmPlugin() :
    AudioProcessor(BusesProperties().withOutput("Output", AudioChannelSet::stereo(), true)) {
  beats_per_second_ = shared_values_.at("beats_per_minute").get();

  for (auto& control : shared_values_) {
    ValueBridge* bridge = new ValueBridge(control.first, control.second.get());
    bridge->setListener(this);
    bridge_lookup_[control.first] = bridge;
    addParameter(bridge);
  }
}

HelmPlugin::~HelmPlugin() {
  midi_manager_ = nullptr;
  keyboard_state_ = nullptr;
}

SynthGuiInterface* HelmPlugin::getGuiInterface() {
#if !HEADLESS
  AudioProcessorEditor* editor = getActiveEditor();
  if (editor)
    return dynamic_cast<SynthGuiInterface*>(editor);
#endif
  return nullptr;
}

void HelmPlugin::beginChangeGesture(const std::string& name) {
  bridge_lookup_[name]->beginChangeGesture();
}

void HelmPlugin::endChangeGesture(const std::string& name) {
  bridge_lookup_[name]->endChangeGesture();
}

void HelmPlugin::setValueNotifyHost(const std::string& name, mopo::mopo_float value) {
  ValueBridge* bridge = bridge_lookup_.at(name);
  bridge->setValueNotifyHost(bridge->convertToPluginValue(value));
}

const CriticalSection& HelmPlugin::getCriticalSection() {
  return getCallbackLock();
}

const String HelmPlugin::getName() const {
  return JucePlugin_Name;
}

bool HelmPlugin::acceptsMidi() const {
#if JucePlugin_WantsMidiInput
  return true;
#else
  return false;
#endif
}

bool HelmPlugin::producesMidi() const {
#if JucePlugin_ProducesMidiOutput
  return true;
#else
  return false;
#endif
}

double HelmPlugin::getTailLengthSeconds() const {
  return 0.0;
}

int HelmPlugin::getNumPrograms() {
  return 1;
}

int HelmPlugin::getCurrentProgram() {
  return 0;
}

void HelmPlugin::setCurrentProgram(int index) { }

const String HelmPlugin::getProgramName(int index) {
  return "";
}

void HelmPlugin::changeProgramName(int index, const String& new_name) { }

void HelmPlugin::prepareToPlay(double sample_rate, int buffer_size) {
  engine_.setSampleRate(sample_rate);
  engine_.setBufferSize(std::min<int>(buffer_size, MAX_BUFFER_PROCESS));
  engine_.updateRouting();
}

void HelmPlugin::releaseResources() {
  // When playback stops, you can use this as an opportunity to free up any
  // spare memory, etc.
}

void HelmPlugin::processBlock(AudioSampleBuffer& buffer, MidiBuffer& midi_messages) {
  int total_samples = buffer.getNumSamples();
  int num_channels = getTotalNumOutputChannels();
  AudioPlayHead* play_head = getPlayHead();
  const auto position = play_head ? play_head->getPosition() : Optional<AudioPlayHead::PositionInfo>();
  if (position.hasValue()) {
    if (position->getBpm().orFallback(0.0) > 0.0)
      beats_per_second_->set(*position->getBpm() / 60.0);

    if ((position->getIsPlaying() || position->getIsRecording()) && position->getTimeInSamples().hasValue())
      engine_.correctToTime(*position->getTimeInSamples());
  }

  processControlChanges();
  processModulationChanges();

  keyboard_state_->processNextMidiBuffer(midi_messages, 0, total_samples, false); // only to know which notes are held

  for (int sample_offset = 0; sample_offset < total_samples;) {
    int num_samples = std::min<int>(total_samples - sample_offset, MAX_BUFFER_PROCESS);

    processMidi(midi_messages, sample_offset, sample_offset + num_samples);
    processAudio(&buffer, num_channels, num_samples, sample_offset);

    sample_offset += num_samples;
  }
}

bool HelmPlugin::hasEditor() const {
  return true;
}

AudioProcessorEditor* HelmPlugin::createEditor() {
#if HEADLESS
  return nullptr;
#else
  return new HelmEditor(*this);
#endif
}

void HelmPlugin::parameterChanged(const std::string& name, mopo::mopo_float value) {
  valueChangedExternal(name, value);
}

void HelmPlugin::patchSelectedThroughMidi(int bank, int folder, int patch) {
  if (find_patch && loadPatchText(find_patch(bank, folder, patch)))
    updateHostDisplay(ChangeDetails().withParameterInfoChanged(true).withNonParameterStateChanged(true));
}

bool HelmPlugin::loadPatchText(const String& text) {
  var state;
  if (JSON::parse(text, state).failed() || !state.isObject())
    return false;

  loadFromVar(state);
  return true;
}

void HelmPlugin::getStateInformation(MemoryBlock& dest_data) {
  MemoryOutputStream stream(dest_data, false);
  stream.writeString(JSON::toString(LoadSave::stateToVar(this, save_info_)));
}

void HelmPlugin::setStateInformation(const void* data, int size_in_bytes) {
  MemoryInputStream stream(data, size_in_bytes, false);
  if (!loadPatchText(stream.readEntireStreamAsString()))
    return;

#if !HEADLESS
  SynthGuiInterface* editor = getGuiInterface();
  if (editor)
    editor->updateFullGui();
#endif
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
  return new HelmPlugin();
}
