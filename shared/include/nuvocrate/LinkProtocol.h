#pragma once

// The control channel between NuvoCrate and NuvoCrate Link (NUVOCRATE_PLAN.md section 2): small JSON messages over a
// local socket bound to 127.0.0.1 (juce::InterprocessConnection, which frames each message). Never used on an audio
// thread: transport goes through the ring's snapshots, audio through its frames.
//
// plugin -> app
//   hello    {proto, instance, ring, epoch, sampleRate, latency, maxBlock, host, track, role, output, aux, keySource,
//             key}                          on connect, and again whenever the ring is re-made
//   state    {role, output, aux, keySource, track}                         when the user changes one
//   key      {tonic, minor, name, camelot, confidence, source, locked}      the session key, when it changes
// app -> plugin
//   welcome  {proto, app, role}                 the role the app gives it (one SESSION per app)
//   role     {role}                             another instance took SESSION, or this one got it
//   playing  {name, layer}                      what this instance is playing now (empty name: nothing)

#include <juce_core/juce_core.h>

namespace nuvocrate::link
{
inline constexpr int protocolVersion = 1;
inline constexpr int defaultPort = 52881;
inline constexpr juce::uint32 connectionMagic = 0x4e43524b; // "NCRK"

namespace roles
{
inline const juce::String automatic = "auto", session = "session", output = "output";
}
namespace keySources
{
inline const juce::String listen = "listen", trackName = "track", manual = "manual";
}
namespace outputs
{
inline const juce::StringArray names { "mix", "A", "B", "C", "D" };
inline int index(const juce::String& name) { return juce::jmax(0, names.indexOf(name)); }
}

struct SessionKey
{
    int tonic = -1;      // 0..11, -1 unknown
    bool minor = false;
    juce::String name;   // "A minor", "D Dorian"
    juce::String camelot;
    double confidence = 0.0;
    juce::String source; // listen / track / manual
    bool locked = false;

    [[nodiscard]] bool isValid() const { return tonic >= 0 && tonic < 12; }
    bool operator==(const SessionKey& o) const
    {
        return tonic == o.tonic && minor == o.minor && name == o.name && camelot == o.camelot && source == o.source
               && locked == o.locked && std::abs(confidence - o.confidence) < 0.01;
    }

    [[nodiscard]] juce::var toVar() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("tonic", tonic);
        o->setProperty("minor", minor);
        o->setProperty("name", name);
        o->setProperty("camelot", camelot);
        o->setProperty("confidence", confidence);
        o->setProperty("source", source);
        o->setProperty("locked", locked);
        return juce::var(o);
    }
    static SessionKey fromVar(const juce::var& v)
    {
        SessionKey k;
        if (! v.isObject())
            return k;
        k.tonic = static_cast<int>(v.getProperty("tonic", -1));
        k.minor = static_cast<bool>(v.getProperty("minor", false));
        k.name = v.getProperty("name", {}).toString();
        k.camelot = v.getProperty("camelot", {}).toString();
        k.confidence = static_cast<double>(v.getProperty("confidence", 0.0));
        k.source = v.getProperty("source", {}).toString();
        k.locked = static_cast<bool>(v.getProperty("locked", false));
        return k;
    }
};

inline juce::MemoryBlock encode(const juce::var& message)
{
    const auto text = juce::JSON::toString(message, true);
    return juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

inline juce::var decode(const juce::MemoryBlock& block)
{
    juce::var result;
    if (juce::JSON::parse(block.toString(), result).failed() || ! result.isObject())
        return {};
    return result;
}

inline juce::var makeMessage(const juce::String& type)
{
    auto* o = new juce::DynamicObject();
    o->setProperty("type", type);
    return juce::var(o);
}

// Where the app leaves its own path so a plugin can launch it ("OPEN APP"), and where its settings live: NuvoCrate in
// %APPDATA% on Windows, ~/Library/Application Support/NuvoCrate on macOS.
inline juce::File appDataFolder()
{
    const auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
   #if JUCE_MAC
    return base.getChildFile("Application Support").getChildFile("NuvoCrate");
   #else
    return base.getChildFile("NuvoCrate");
   #endif
}

// What the system's file manager is called, for "Show in ...".
inline juce::String fileManagerName()
{
   #if JUCE_MAC
    return "Finder";
   #else
    return "Explorer";
   #endif
}
inline juce::File appLocationFile() { return appDataFolder().getChildFile("app-location.txt"); }
} // namespace nuvocrate::link
