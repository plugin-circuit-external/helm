/*
    Helm's editor as ui.wasm.

    The stand-in processor is the original's own HelmPlugin, never playing: the editor reads and edits it directly. What was
    edited beside parameters goes to the module, what the module's engine shows comes back into the stand-in's outputs
    (sync.h). The editor draws with OpenGL, which circuit-forge runs on WebGL 2 (circuit_forge_opengl).
*/

#include <emscripten.h>

#include "JuceHeader.h"
#include "sync.h"
#include "helm_editor.h"

#include <wclap_juce/editor.h>
#include <wclap_juce/editor_bridge.h>

EM_JS (void, wclap_js_send, (const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.send) host.send (HEAPU8.slice (data, data + size));
});

namespace
{
using ProcessorBridge = juce::webclap::ProcessorBridge;

void sendToHost (const void* data, size_t size) { wclap_js_send (data, (int) size); }

struct App final : private juce::MidiKeyboardState::Listener
{
    explicit App (double ratio)
        : pixelRatio (ratio)
    {
        // The browser lists the folders that exist when it is created
        helm_sync::openFactoryPatches()->uncompressTo (LoadSave::getBankDirectory());
        files.setShipped();
        LoadSave::getUserBankDirectory();

        processor = std::make_unique<HelmPlugin>();
        displayed = helm_sync::getDisplayed (*processor);
        peaks = processor->getModSource ("peak_meter");

        bridge = std::make_unique<ProcessorBridge> (*processor, sendToHost);
        bridge->onRemoteState = [this]
        {
            if (editor != nullptr)
                editor->notifyFresh(); // shows the patch's name
        };
        // A loaded patch goes to the module as a whole. Saving one only changes its name, which must not interrupt the sound
        bridge->sendStateChange = [this]
        {
            if (processor->takeLoaded())
                return ! (sendsWholeState = true);
            addEdit ({ "info", processor->getPatchName(), processor->getFolderName(), processor->getAuthor() });
            return true;
        };
        bridge->onPluginFrame = [this] (uint8_t type, const uint8_t* payload, size_t size) { receiveFrame (type, payload, size); };

        processor->on_modulation = [this] (const std::string& source, const std::string& destination, double amount) { addEdit ({ "modulation", juce::String (source), juce::String (destination), amount }); };
        processor->on_command = [this] (const std::string& command, const std::string& argument) { addEdit ({ juce::String (command), juce::String (argument) }); };
        processor->getKeyboardState()->addListener (this);

        editor.reset (dynamic_cast<HelmEditor*> (processor->createEditorIfNeeded()));
    }

    void receive (const void* data, size_t size)
    {
        receiving = true;
        bridge->receive (data, size);
        processor->takeLoaded();
        receiving = false;
    }

    void tick (double timeMs)
    {
        sendsWholeState = false;
        bridge->flush();
        if (sendsWholeState)
        {
            // The module has it all now
            bridge->assumeRemoteHasCurrentValues();
            edits.clear();
        }

        if (! edits.isEmpty())
        {
            const auto text = juce::JSON::toString (juce::var (std::exchange (edits, {})), true).toStdString();
            bridge->sendPluginFrame (helm_sync::kEdit, text.data(), text.size());
        }

        if (hasUserFiles && timeMs - lastFiles > 100.0)
        {
            lastFiles = timeMs;
            files.sendChanges ([this] (const std::vector<uint8_t>& payload) { bridge->sendPluginFrame (helm_sync::kFile, payload.data(), payload.size()); }, 4 << 20);
        }
    }

    double pixelRatio;
    std::unique_ptr<HelmPlugin> processor;
    std::unique_ptr<ProcessorBridge> bridge;
    std::unique_ptr<HelmEditor> editor;
    int lastWidth = 0, lastHeight = 0;

private:
    void addEdit (juce::Array<juce::var> edit)
    {
        if (receiving)
            return;

        // Of a dragged modulation only the newest amount counts
        if (edit[0] == "modulation" && ! edits.isEmpty())
            if (auto* last = edits.getReference (edits.size() - 1).getArray(); last->getReference (0) == edit[0] && last->getReference (1) == edit[1] && last->getReference (2) == edit[2])
                edits.removeLast();
        edits.add (std::move (edit));
    }

    void receiveFrame (uint8_t type, const uint8_t* payload, size_t size)
    {
        switch (type)
        {
            case helm_sync::kStatus: receiveStatus (payload, size); break;
            case helm_sync::kScope:
                if (size == helm_sync::kScopeSize * sizeof (float))
                    std::memcpy (const_cast<float*> (processor->getOutputMemory()), payload, size);
                break;
            case helm_sync::kLearned:
                helm_sync::setMidiMap (*processor, juce::JSON::fromString (juce::String::fromUTF8 ((const char*) payload, (int) size)));
                processor->cancelMidiLearn();
                if (hasUserFiles)
                    LoadSave::saveMidiMapConfig (processor->getMidiManager());
                break;
            case helm_sync::kFile: files.receive (payload, size); break;
            case helm_sync::kFilesDone: userFilesArrived(); break;
            default: break;
        }
    }

    void receiveStatus (const uint8_t* payload, size_t size)
    {
        helm_sync::Status status;
        if (size != sizeof (status) + displayed.size() * sizeof (float))
            return;

        std::memcpy (&status, payload, sizeof (status));
        for (size_t i = 0; i < displayed.size(); ++i)
        {
            float value;
            std::memcpy (&value, payload + sizeof (status) + i * sizeof (value), sizeof (value));
            displayed[i]->buffer[0] = value;
        }
        peaks->buffer[0] = status.peak_left;
        peaks->buffer[1] = status.peak_right;
        processor->valueChanged ("beats_per_minute", status.beats_per_second);

        // Notes that sound in the module: the keyboard shows them. They must not be sent back.
        for (int note = 0; note < 128; ++note)
        {
            const auto bit = 1u << (note % 32);
            const auto now = (status.notes[note / 32] & bit) != 0;
            if (now == ((shownNotes[note / 32] & bit) != 0))
                continue;
            if (now)
                processor->getKeyboardState()->noteOn (1, note, 0.7f);
            else
                processor->getKeyboardState()->noteOff (1, note, 0.0f);
        }
        std::memcpy (shownNotes, status.notes, sizeof (shownNotes));
    }

    /** The user's settings are here: what the editor read when it was created wasn't theirs. */
    void userFilesArrived()
    {
        if (std::exchange (hasUserFiles, true))
            return;

        editor->userFilesChanged();
    }

    void handleNoteOn (juce::MidiKeyboardState*, int channel, int note, float velocity) override
    {
        if (! receiving)
            bridge->sendMidi (juce::MidiMessage::noteOn (channel, note, velocity));
    }

    void handleNoteOff (juce::MidiKeyboardState*, int channel, int note, float velocity) override
    {
        if (! receiving)
            bridge->sendMidi (juce::MidiMessage::noteOff (channel, note, velocity));
    }

    wclap_juce::FileSync files { LoadSave::getDataDirectory() };
    juce::Array<juce::var> edits;
    std::vector<mopo::Output*> displayed;
    mopo::Output* peaks = nullptr;
    uint32_t shownNotes[4] {};
    double lastFiles = 0.0;
    bool receiving = false, sendsWholeState = false, hasUserFiles = false;
};

std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juceInitialiser;
App* app = nullptr;
} // namespace

extern "C"
{
EMSCRIPTEN_KEEPALIVE void wclap_ui_set_screen (int width, int height)
{
    juce::webclap::setScreenSize (width, height);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_init (double pixelRatio)
{
    if (app != nullptr)
        return 1;

    juce::webclap::registerFont (BinaryData::RobotoRegular_ttf, (size_t) BinaryData::RobotoRegular_ttfSize, true);
    juce::webclap::setDesktop (16, 16, pixelRatio);
    juceInitialiser = std::make_unique<juce::ScopedJuceInitialiser_GUI>();

    app = new App (pixelRatio);
    if (app->editor == nullptr)
        return 0;

    app->lastWidth = app->editor->getWidth();
    app->lastHeight = app->editor->getHeight();
    juce::webclap::setDesktop (app->lastWidth, app->lastHeight, pixelRatio);

    app->editor->addToDesktop (0);
    app->editor->setVisible (true);
    app->editor->grabKeyboardFocus();

    app->bridge->sendResize (app->lastWidth, app->lastHeight);
    app->bridge->sendHello();
    return 1;
}

/** Returns the number of dirty rectangles to copy to the canvas. */
EMSCRIPTEN_KEEPALIVE int wclap_ui_frame (double timeMs)
{
    if (app == nullptr)
        return 0;

    const auto changed = juce::webclap::tick (timeMs);
    app->tick (timeMs);

    if (app->editor->getWidth() != app->lastWidth || app->editor->getHeight() != app->lastHeight)
    {
        app->lastWidth = app->editor->getWidth();
        app->lastHeight = app->editor->getHeight();
        app->bridge->sendResize (app->lastWidth, app->lastHeight);
    }

    return changed ? (int) juce::webclap::getDirtyRects().size() : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_set_desktop (int width, int height, double pixelRatio)
{
    if (app != nullptr)
        app->pixelRatio = pixelRatio;

    juce::webclap::setDesktop (width, height, pixelRatio);
}

EMSCRIPTEN_KEEPALIVE const uint8_t* wclap_ui_framebuffer() { return juce::webclap::getFramebuffer(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_width()      { return juce::webclap::getFramebufferWidth(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_height()     { return juce::webclap::getFramebufferHeight(); }

/** x, y, width, height per rectangle, physical pixels. */
EMSCRIPTEN_KEEPALIVE const int* wclap_ui_dirty_rects()
{
    return reinterpret_cast<const int*> (juce::webclap::getDirtyRects().data());
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_mouse (int type, float x, float y, int buttons, int modifiers)
{
    juce::webclap::mouse ((juce::webclap::MouseEventType) type, x, y, buttons, modifiers);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_wheel (float x, float y, float deltaX, float deltaY, int isSmooth, int modifiers)
{
    return juce::webclap::wheel (x, y, deltaX, deltaY, isSmooth != 0, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_key (int isDown, int keyCode, int textCharacter, int modifiers)
{
    return juce::webclap::key (isDown != 0, keyCode, (juce::juce_wchar) textCharacter, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_focus (int hasFocus) { juce::webclap::focus (hasFocus != 0); }

EMSCRIPTEN_KEEPALIVE void wclap_ui_clipboard (const char* utf8)
{
    juce::webclap::setClipboardText (juce::String::fromUTF8 (utf8));
}

/** A protocol frame from the DSP side (relayed by the host). */
EMSCRIPTEN_KEEPALIVE void wclap_ui_receive (const uint8_t* data, int size)
{
    if (app != nullptr)
        app->receive (data, (size_t) size);
}

/** Parameter list as JSON, for test hosts that have no DSP module to ask. Not part of the protocol. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_describe()
{
    static std::string json;

    if (app == nullptr)
        return "[]";

    juce::Array<juce::var> list;

    for (auto* parameter : app->processor->getParameters())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("id", (juce::int64) juce::webclap::ProcessorBridge::clapIdFor (*parameter));
        object->setProperty ("name", parameter->getName (64));
        object->setProperty ("value", parameter->getValue());
        object->setProperty ("text", parameter->getCurrentValueAsText());
        list.add (juce::var (object));
    }

    json = juce::JSON::toString (juce::var (list), true).toStdString();
    return json.c_str();
}

/** Display text for a normalised value, for the same test hosts. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_value_text (uint32_t clapId, double value)
{
    static std::string text;

    if (app == nullptr)
        return "";

    if (auto* parameter = app->bridge->findParameter (clapId))
        text = parameter->getText ((float) value, 32).toStdString();
    else
        text.clear();

    return text.c_str();
}
}
