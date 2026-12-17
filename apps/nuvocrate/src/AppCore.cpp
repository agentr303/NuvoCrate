#include "AppCore.h"

#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
AppCore::AppCore(const Options& o) : options(o)
{
    formats.registerBasicFormats();
    db.open(options.dataFolder.getChildFile("library.db"));
    reloadTagDictionary();
    if (options.loadSettings)
        session.loadSettings();
    scanner.setTempoRangeLow(session.settings().tempoRangeLow);
    if (options.listenForLink)
        link.start();
    if (options.openAudioDevice)
    {
        std::unique_ptr<juce::XmlElement> saved;
        if (session.settings().audioDeviceXml.isNotEmpty())
            saved = juce::parseXML(session.settings().audioDeviceXml);
        devices.initialise(0, 2, saved.get(), true);
        devices.addAudioCallback(&session);
    }
    link.onInstancesChanged = [this] { session.update(); };
    scanner.start();
}

AppCore::~AppCore()
{
    *alive = false;
    loader.removeAllJobs(true, 5000);
    if (options.openAudioDevice)
    {
        if (auto xml = devices.createStateXml())
        {
            session.settings().audioDeviceXml = xml->toString(juce::XmlElement::TextFormat().singleLine());
            session.saveSettings();
        }
        devices.removeAudioCallback(&session);
        devices.closeAudioDevice();
    }
    scanner.stop();
    link.stop();
    engine.stopAll();
}

// ---- Tag dictionary -----------------------------------------------------------------------------------------------------
namespace
{
juce::var emptyTagOverrides()
{
    auto* o = new juce::DynamicObject();
    o->setProperty("about", "NuvoCrate's tag dictionary: your own words, renames and removals, laid over the built-in words. "
                            "Edit and save, then press RELOAD in Settings (or restart NuvoCrate); the library is tagged again "
                            "from the file and folder names. "
                            "words: a word or phrase in names -> the tag it gives (\"\" for none), e.g. \"djembe\": \"Percussion\". "
                            "renames: a tag -> another (\"\" removes it), e.g. \"Hats\": \"Hi-Hats\". "
                            "negations: words that keep the next word's tag off, as \"no\" does in \"drum_loop_no_kick\". "
                            "groups: a tag -> its group in FIND (sound, role, feel, genre or other), e.g. \"Dusty\": \"feel\".");
    o->setProperty("words", juce::var(new juce::DynamicObject()));
    o->setProperty("renames", juce::var(new juce::DynamicObject()));
    o->setProperty("negations", juce::Array<juce::var>());
    o->setProperty("groups", juce::var(new juce::DynamicObject()));
    return juce::var(o);
}

juce::DynamicObject* section(juce::var& overrides, const char* name)
{
    auto* root = overrides.getDynamicObject();
    if (root == nullptr)
        return nullptr;
    if (root->getProperty(name).getDynamicObject() == nullptr)
        root->setProperty(name, juce::var(new juce::DynamicObject()));
    return root->getProperty(name).getDynamicObject();
}
} // namespace

juce::String AppCore::reloadTagDictionary()
{
    const auto file = tagDictionaryFile();
    juce::String error;
    juce::var parsed;
    if (! file.existsAsFile())
    {
        parsed = emptyTagOverrides();
        file.getParentDirectory().createDirectory();
        file.replaceWithText(juce::JSON::toString(parsed));
    }
    else
    {
        const auto result = juce::JSON::parse(file.loadFileAsString(), parsed);
        if (result.failed() || parsed.getDynamicObject() == nullptr)
        {
            error = "tag-dictionary.json could not be read (" + (result.failed() ? result.getErrorMessage() : juce::String("not an object"))
                    + "); the last words read stay in use.";
            parsed = tagOverrides.isObject() ? tagOverrides : emptyTagOverrides();
        }
    }
    tagOverrides = parsed;
    nuvo::analysis::TagDictionary dictionary;
    dictionary.applyOverrides(tagOverrides);
    db.setTagDictionary(dictionary);
    return error;
}

void AppCore::setTagRename(const juce::String& from, const juce::String& to)
{
    if (! tagOverrides.isObject())
        tagOverrides = emptyTagOverrides();
    auto* renames = section(tagOverrides, "renames");
    if (renames == nullptr)
        return;
    juce::NamedValueSet updated;
    for (const auto& p : renames->getProperties())
    {
        const auto key = p.name.toString();
        if (key.equalsIgnoreCase(from) || (to.isNotEmpty() && key.equalsIgnoreCase(to)))
            continue; // replaced below; and the new name is not itself renamed away
        updated.set(p.name, p.value.toString().equalsIgnoreCase(from) ? juce::var(to) : p.value); // a chain ending at `from`
    }
    updated.set(juce::Identifier(from), to);
    renames->clear();
    for (const auto& p : updated)
        renames->setProperty(p.name, p.value);
}

void AppCore::saveTagOverrides()
{
    tagDictionaryFile().replaceWithText(juce::JSON::toString(tagOverrides));
    nuvo::analysis::TagDictionary dictionary;
    dictionary.applyOverrides(tagOverrides);
    db.setTagDictionary(dictionary);
}

void AppCore::renameTag(const juce::String& fromName, const juce::String& toName)
{
    const auto from = fromName.trim(), to = toName.trim();
    if (from.isEmpty() || to.isEmpty() || from == to)
        return;
    const auto group = db.tagGroup(from);
    db.renameTag(from, to);
    setTagRename(from, to);
    nuvo::analysis::TagDictionary current;
    current.applyOverrides(tagOverrides);
    if (current.groupFor(to) != group) // the new name keeps the old one's group
        if (auto* groups = section(tagOverrides, "groups"))
            groups->setProperty(juce::Identifier(to), group);
    saveTagOverrides();
}

void AppCore::setTagGroup(const juce::String& tagName, const juce::String& group)
{
    const auto tag = tagName.trim();
    if (tag.isEmpty() || ! nuvo::analysis::tagGroupIds().contains(group))
        return;
    if (! tagOverrides.isObject())
        tagOverrides = emptyTagOverrides();
    auto* groups = section(tagOverrides, "groups");
    if (groups == nullptr)
        return;
    for (const auto& p : juce::NamedValueSet(groups->getProperties()))
        if (p.name.toString().equalsIgnoreCase(tag))
            groups->removeProperty(p.name);
    groups->setProperty(juce::Identifier(tag), group);
    saveTagOverrides();
}

void AppCore::deleteTag(const juce::String& tagName)
{
    const auto tag = tagName.trim();
    if (tag.isEmpty())
        return;
    db.deleteTag(tag);
    setTagRename(tag, {});
    saveTagOverrides();
}

void AppCore::loadVoice(int voice, const SampleRow& row, bool start)
{
    const int id = ++requestIds[static_cast<std::size_t>(voice)];
    auto flag = alive;
    const bool trimHead = session.settings().startAtFirstSound;
    loader.addJob([this, flag, voice, row, start, id, trimHead] {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        auto src = loadSource(fm, row, trimHead);
        juce::MessageManager::callAsync([this, flag, voice, id, start, src] {
            if (! flag->load() || requestIds[static_cast<std::size_t>(voice)] != id)
                return;
            if (src == nullptr)
            {
                if (voice == 0)
                    previewRow = {};
                if (onPlayersChanged)
                    onPlayersChanged();
                return;
            }
            engine.load(voice, src, start);
            if (onPlayersChanged)
                onPlayersChanged();
        });
    });
}

void AppCore::preview(const SampleRow& row)
{
    previewRow = row;
    db.notePlayed(row.id);
    loadVoice(0, row, true);
    updateNowPlaying();
    if (onPlayersChanged)
        onPlayersChanged();
}

void AppCore::stopPreview()
{
    ++requestIds[0];
    engine.stop(0);
    updateNowPlaying();
    if (onPlayersChanged)
        onPlayersChanged();
}

void AppCore::togglePreview(const SampleRow& row)
{
    if (row.id == previewRow.id && engine.isPlaying(0))
        stopPreview();
    else
        preview(row);
}

void AppCore::toLayer(int layer, const SampleRow& row)
{
    layerRows[static_cast<std::size_t>(layer)] = row;
    loadVoice(layer + 1, row, false);
    updateNowPlaying();
}

void AppCore::clearLayer(int layer)
{
    layerRows[static_cast<std::size_t>(layer)] = {};
    ++requestIds[static_cast<std::size_t>(layer + 1)];
    engine.load(layer + 1, nullptr, false);
    updateNowPlaying();
    if (onPlayersChanged)
        onPlayersChanged();
}

void AppCore::startLayers()
{
    for (int i = 1; i < PlaybackEngine::numVoices; ++i)
        engine.start(i);
    updateNowPlaying();
}

void AppCore::stopLayers()
{
    for (int i = 1; i < PlaybackEngine::numVoices; ++i)
        engine.stop(i);
    updateNowPlaying();
}

void AppCore::updateNowPlaying()
{
    std::array<juce::String, 5> names;
    names[0] = previewRow.name;
    for (int i = 0; i < 4; ++i)
        names[static_cast<std::size_t>(i + 1)] = layerRows[static_cast<std::size_t>(i)].name;
    link.setNowPlaying(names);
}

juce::File AppCore::renderFolder()
{
    auto f = session.settings().dragFolder;
    if (f == juce::File())
        f = options.dataFolder.getChildFile("Renders");
    f.createDirectory();
    return f;
}

juce::File AppCore::renderPreviewForDrag()
{
    if (previewRow.id == 0)
        return {};
    const auto t = engine.target();
    juce::String suffix;
    if (previewRow.type == 2 && t.syncTempo)
        suffix << " " << juce::String(t.bpm, 1).trimCharactersAtEnd("0").trimCharactersAtEnd(".") << "bpm";
    const auto st = session.state();
    if (st.key >= 0 && t.followKey)
        suffix << " " << rk::camelotCode(st.key) << " " << rk::keyShortName(st.key);
    const auto base = previewRow.name.upToLastOccurrenceOf(".", false, false) + suffix;
    auto file = renderFolder().getNonexistentChildFile(juce::File::createLegalFileName(base), ".wav", false);
    if (! engine.renderVoiceToFile(0, file))
        return {};
    db.noteDragged(previewRow.id);
    return file;
}

juce::File AppCore::renderLayersForDrag(bool stems, std::array<juce::File, 4>* stemFiles)
{
    const auto st = session.state();
    const double beats = session.settings().layerBars * st.numerator;
    const auto stamp = juce::Time::getCurrentTime().formatted("%H%M%S");
    auto mix = renderFolder().getNonexistentChildFile("Layers " + stamp, ".wav", false);
    std::array<juce::File, 4> files;
    if (stems)
        for (int i = 0; i < 4; ++i)
            files[static_cast<std::size_t>(i)] = renderFolder().getNonexistentChildFile(
                "Layer " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + i)) + " " + stamp, ".wav", false);
    if (! engine.renderLayersToFiles(beats, mix, stems ? &files : nullptr))
        return {};
    if (stemFiles != nullptr)
        *stemFiles = files;
    return mix;
}

void AppCore::clearRenderCache()
{
    for (const auto& f : renderFolder().findChildFiles(juce::File::findFiles, false, "*.wav"))
        f.deleteFile();
}
} // namespace nuvocrate
