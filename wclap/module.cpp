// Helm as module.wasm: the original's processor, compiled with HEADLESS (no editor code), wrapped by circuit-forge's
// plugin.cpp. HelmPage is the module's end of sync.h.

#include <wclap_juce/plugin.h>

#include <clap/plugin-features.h>

#include "sync.h"

namespace
{
/** Which patch a MIDI program change means: bank and folder are counted in the order of the browser. */
juce::String findPatch (const helm_sync::FileSync& files, int bankIndex, int folderIndex, int patchIndex)
{
    struct Patch
    {
        juce::String bank, folder, name;
        int factoryIndex;
        std::string path;
    };
    std::vector<Patch> patches;

    const auto userFiles = files.list();
    const auto add = [&patches] (const juce::String& path, int factoryIndex, const std::string& file)
    {
        const auto parts = juce::StringArray::fromTokens (path, "/", {});
        if (parts.size() == 3 && parts[2].endsWith ("." + juce::String (mopo::PATCH_EXTENSION)))
            patches.push_back ({ parts[0], parts[1], parts[2], factoryIndex, file });
    };

    const auto factory = helm_sync::openFactoryPatches();
    for (int i = 0; i < factory->getNumEntries(); ++i)
        if (userFiles.count (("Patches/" + factory->getEntry (i)->filename).toStdString()) == 0) // the user has changed it
            add (factory->getEntry (i)->filename, i, {});
    for (const auto& file : userFiles)
        if (const juce::String path (file.first); path.startsWith ("Patches/"))
            add (path.fromFirstOccurrenceOf ("/", false, false), -1, file.first);

    std::sort (patches.begin(), patches.end(), [] (const Patch& a, const Patch& b)
    {
        if (a.bank != b.bank)
            return (a.bank == "Factory Presets") != (b.bank == "Factory Presets") ? a.bank == "Factory Presets" : a.bank.toLowerCase() < b.bank.toLowerCase();
        if (a.folder != b.folder)
            return a.folder.toLowerCase() < b.folder.toLowerCase();
        return a.name.toLowerCase() < b.name.toLowerCase();
    });

    // Too high a number means the last one, none selected (negative) means all
    const auto keep = [&patches] (int index, const auto& key)
    {
        if (index < 0 || patches.empty())
            return;
        std::vector<juce::String> keys;
        for (const auto& patch : patches)
            if (keys.empty() || keys.back() != key (patch))
                keys.push_back (key (patch));
        const auto wanted = keys[std::min ((size_t) index, keys.size() - 1)];
        patches.erase (std::remove_if (patches.begin(), patches.end(), [&] (const Patch& p) { return key (p) != wanted; }), patches.end());
    };
    keep (bankIndex, [] (const Patch& p) { return p.bank; });
    keep (folderIndex, [] (const Patch& p) { return p.bank + "/" + p.folder; });

    if (patches.empty() || patchIndex < 0)
        return {};

    const auto& patch = patches[std::min ((size_t) patchIndex, patches.size() - 1)];
    if (patch.factoryIndex < 0)
        return files.load (patch.path).toString();
    const std::unique_ptr<juce::InputStream> stream (factory->createStreamForEntry (patch.factoryIndex));
    return stream != nullptr ? stream->readEntireStreamAsString() : juce::String();
}

struct HelmPage final : wclap_juce::PageExtension
{
    void opened() override
    {
        justOpened = true;
        files.forget();
        sendingFiles = true;
    }

    void receive (juce::AudioProcessor& processor, uint8_t type, const void* payload, size_t size) override
    {
        const auto* bytes = static_cast<const uint8_t*> (payload);

        if (type == helm_sync::kFile)
            files.receive (bytes, size);
        else if (type == helm_sync::kEdit)
            pageEditedState = helm_sync::applyEdits (static_cast<HelmPlugin&> (processor), juce::JSON::fromString (juce::String::fromUTF8 (static_cast<const char*> (payload), (int) size)));
    }

    void runMainThread (juce::AudioProcessor& processor) override
    {
        auto& synth = static_cast<HelmPlugin&> (processor);
        if (synth.find_patch == nullptr)
        {
            synth.find_patch = [this] (int bank, int folder, int patch) { return findPatch (files, bank, folder, patch); };
            LoadSave::loadConfig (synth.getMidiManager());
        }
        synth.runMainThread();
    }

    bool needsMainThread (juce::AudioProcessor& processor) const noexcept override
    {
        return static_cast<HelmPlugin&> (processor).needsMainThread();
    }

    void update (juce::AudioProcessor& processor, const Sender& send) override
    {
        auto& synth = static_cast<HelmPlugin&> (processor);
        const auto first = std::exchange (justOpened, false);
        if (first)
        {
            displayed = helm_sync::getDisplayed (synth);
            peaks = synth.getModSource ("peak_meter");
            sentStatus.clear();
            sentScope.clear();
        }

        if (sendingFiles && files.sendChanges ([&] (const std::vector<uint8_t>& payload) { send (helm_sync::kFile, payload.data(), payload.size()); }, 1 << 20))
        {
            sendingFiles = false;
            send (helm_sync::kFilesDone, nullptr, 0);
        }

        if (synth.getMidiManager()->takeMapChanged() || first)
        {
            const auto text = juce::JSON::toString (helm_sync::getMidiMap (synth), true).toStdString();
            send (helm_sync::kLearned, text.data(), text.size());
        }

        sendStatus (synth, send);

        std::vector<float> scope (synth.getOutputMemory(), synth.getOutputMemory() + helm_sync::kScopeSize);
        if (scope != sentScope)
        {
            sentScope.swap (scope);
            send (helm_sync::kScope, sentScope.data(), sentScope.size() * sizeof (float));
        }
    }

private:
    void sendStatus (HelmPlugin& synth, const Sender& send)
    {
        helm_sync::Status status;
        status.beats_per_second = (float) synth.getSharedValue ("beats_per_minute");
        status.peak_left = (float) peaks->buffer[0];
        status.peak_right = (float) peaks->buffer[1];
        for (int note = 0; note < 128; ++note)
            if (synth.getKeyboardState()->isNoteOnForChannels (0xffff, note))
                status.notes[note / 32] |= 1u << (note % 32);

        std::vector<uint8_t> frame (sizeof (status) + displayed.size() * sizeof (float));
        std::memcpy (frame.data(), &status, sizeof (status));
        auto* p = frame.data() + sizeof (status);
        for (const auto* output : displayed)
        {
            const auto value = (float) output->buffer[0];
            std::memcpy (p, &value, sizeof (value));
            p += sizeof (value);
        }
        if (frame != sentStatus)
        {
            sentStatus.swap (frame);
            send (helm_sync::kStatus, sentStatus.data(), sentStatus.size());
        }
    }

    bool justOpened = false, sendingFiles = false;
    helm_sync::FileSync files;
    std::vector<mopo::Output*> displayed;
    mopo::Output* peaks = nullptr;
    std::vector<uint8_t> sentStatus;
    std::vector<float> sentScope;
};
} // namespace

std::unique_ptr<wclap_juce::PageExtension> wclap_juce::createPageExtension() { return std::make_unique<HelmPage>(); }

const wclap_juce::PluginInfo& wclap_juce::getPluginInfo()
{
    static const char* const features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

    static const PluginInfo info {
        "org.tytel.helm",
        "Helm",
        "Matt Tytel",
        "https://tytel.org/helm",
        ProjectInfo::versionString,
        "Polyphonic synthesizer with modulation you can see",
        features,
        "/ui/index.html",
        mopo::DEFAULT_WINDOW_WIDTH,
        mopo::DEFAULT_WINDOW_HEIGHT
    };

    return info;
}
