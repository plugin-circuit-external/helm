// Stands in for the Projucer's JuceHeader.h: the kit's JUCE modules, the embedded files, and this port's name.
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_events/juce_events.h>
#include <juce_graphics/juce_graphics.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>
#if !HEADLESS
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_opengl/juce_opengl.h>
#include "BinaryData.h"
#endif

using namespace juce;
#if !HEADLESS
using namespace juce::gl;
#endif

namespace ProjectInfo {
  const char* const projectName = "Helm";
  const char* const companyName = "Matt Tytel";
  const char* const versionString = "0.9.0"; // the source's version, written into presets
  const int versionNumber = 0x900;
}
