#pragma once

// The audio path between NuvoCrate and one NuvoCrate Link instance (NUVOCRATE_PLAN.md section 2).
//
// One memory-mapped file per plugin instance, made by the plugin (it knows its sample rate and block size), opened by
// the app. Everything in it is lock-free, single-writer:
//
//   transport snapshots   plugin -> app. Every block the plugin's audio thread files {frame, ppq, bpm, playing, ...}
//                         in a 256-slot ring and then publishes the count. The app reads every snapshot, so a jump or
//                         a tempo change is placed to the block, without the app ever being called from the host.
//   audio frames          app -> plugin. 10 channels per frame (mix L/R, then layers A-D L/R), at the plugin's own
//                         frame count. The app writes ahead and publishes writePos; the plugin reads, never waits, and
//                         counts an underrun (and plays silence) when a frame isn't there yet.
//
// Timing: the plugin reports `latency` samples to the host, so the host plays this track `latency` early. The audio
// written for frame f is therefore the music at the host position of frame f - latency, which the app knows exactly
// from the snapshots by the time it renders f: no prediction, and a jump lands where the host jumped.
//
// The header is plain data at fixed offsets (no pointers), read with std::atomic_ref where it is shared.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>

#include <juce_core/juce_core.h>

namespace nuvocrate::link
{
inline constexpr std::uint32_t ringMagic = 0x4e43524c; // "NCRL"
inline constexpr std::uint32_t ringVersion = 1;
inline constexpr int numChannels = 10;      // mix L/R, A L/R, B L/R, C L/R, D L/R
inline constexpr int numOutputs = 5;        // mix, A, B, C, D
inline constexpr int snapshotSlots = 256;
inline constexpr int defaultCapacity = 1 << 16; // frames (1.36 s at 48 kHz)

enum SnapshotFlags : std::int32_t
{
    playing = 1,
    hasPpq = 2,
    nonRealtime = 4,
    hasBar = 8,
    recording = 16,
    looping = 32,
};

struct Snapshot
{
    std::int64_t frame = 0;     // the plugin's frame count at the block's first sample
    std::int32_t numSamples = 0;
    std::int32_t flags = 0;
    double ppq = 0.0;           // host beat position at the block's first sample
    double bpm = 120.0;
    double barStartPpq = 0.0;
    double wallMs = 0.0;        // juce::Time::getMillisecondCounterHiRes at the block (machine-wide clock)
    std::int32_t numerator = 4, denominator = 4;

    [[nodiscard]] bool isPlaying() const { return (flags & playing) != 0; }
};

#if defined(_MSC_VER)
 #pragma warning(push)
 #pragma warning(disable : 4324) // padded for alignas: intended
#endif
struct alignas(64) RingHeader
{
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t channels;
    std::uint32_t capacity;     // frames, a power of two
    double sampleRate;
    std::int32_t latency;
    std::int32_t maxBlock;
    std::int64_t epoch;         // bumped by the plugin each time it re-makes the ring (a new rate or latency)
    alignas(8) std::int64_t writePos;       // app: frames written so far (the next frame it will write)
    alignas(8) std::int64_t readPos;        // plugin: the frame after its last block
    alignas(8) std::int64_t underruns;      // plugin: blocks that found no audio while the app was attached
    alignas(8) std::int64_t appHeartbeat;   // app: bumped by the render loop, so the plugin can tell it is alive
    alignas(8) std::int64_t snapshotCount;  // plugin: snapshots filed so far
    alignas(8) std::int64_t attached;       // app: 1 while it renders into this ring
    Snapshot snapshots[snapshotSlots];
    // plugin: SYNC, the user's correction (samples; + plays the app's audio later). In what was the header's tail
    // padding, so the layout and size are unchanged: a plugin from before it leaves it 0 (the file is made zeroed).
    alignas(8) std::int64_t syncOffset;
};
#if defined(_MSC_VER)
 #pragma warning(pop)
#endif

static_assert(std::is_trivially_copyable_v<Snapshot>);
static_assert(std::is_trivially_copyable_v<RingHeader>);
static_assert(sizeof(RingHeader) == 14464, "the ring's layout is shared with installed plugins: don't change its size");

[[nodiscard]] inline std::size_t ringBytes(int capacity)
{
    return sizeof(RingHeader) + static_cast<std::size_t>(capacity) * numChannels * sizeof(float);
}

template <typename T>
[[nodiscard]] inline std::atomic_ref<T> ref(T& v)
{
    return std::atomic_ref<T>(v);
}

// The folder rings are made in (local, per user).
[[nodiscard]] inline juce::File ringFolder()
{
    return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("NuvoCrate").getChildFile("link");
}

class LinkRing
{
public:
    // Plugin: make (or remake) the file and map it. Message thread / prepareToPlay only.
    bool create(const juce::File& file, double sampleRate, int latency, int maxBlock, std::int64_t epoch, int capacity = defaultCapacity)
    {
        close();
        file.getParentDirectory().createDirectory();
        {
            juce::FileOutputStream out(file);
            if (! out.openedOk())
                return false;
            out.setPosition(0);
            out.truncate();
            const std::size_t bytes = ringBytes(capacity);
            juce::HeapBlock<char> zeros(65536, true);
            for (std::size_t written = 0; written < bytes; written += 65536)
                out.write(zeros, std::min<std::size_t>(65536, bytes - written));
            out.flush();
        }
        if (! map(file))
            return false;
        auto& h = header();
        h.channels = numChannels;
        h.capacity = static_cast<std::uint32_t>(capacity);
        h.sampleRate = sampleRate;
        h.latency = latency;
        h.maxBlock = maxBlock;
        h.epoch = epoch;
        ref(h.version).store(ringVersion, std::memory_order_relaxed);
        ref(h.magic).store(ringMagic, std::memory_order_release);
        return true;
    }

    // App: map a ring the plugin made. Fails when it isn't one (or is a newer version).
    bool open(const juce::File& file)
    {
        close();
        if (! map(file))
            return false;
        auto& h = header();
        if (ref(h.magic).load(std::memory_order_acquire) != ringMagic || h.version != ringVersion || h.channels != numChannels
            || h.capacity == 0 || (h.capacity & (h.capacity - 1)) != 0 || mapped->getSize() < ringBytes(static_cast<int>(h.capacity)))
        {
            close();
            return false;
        }
        return true;
    }

    void close()
    {
        mapped.reset();
        data = nullptr;
    }

    [[nodiscard]] bool isOpen() const { return mapped != nullptr; }
    [[nodiscard]] RingHeader& header() const { return *static_cast<RingHeader*>(mapped->getData()); }
    [[nodiscard]] int capacity() const { return static_cast<int>(header().capacity); }
    [[nodiscard]] double sampleRate() const { return header().sampleRate; }
    [[nodiscard]] int latency() const { return header().latency; }
    // SYNC (samples, + later): set by the plugin, read by the app as it renders.
    void setSyncOffset(std::int64_t samples) { ref(header().syncOffset).store(samples, std::memory_order_relaxed); }
    [[nodiscard]] std::int64_t syncOffset() const { return ref(header().syncOffset).load(std::memory_order_relaxed); }

    // ---- Plugin (audio thread) ----
    void publishSnapshot(const Snapshot& s)
    {
        auto& h = header();
        const auto count = ref(h.snapshotCount).load(std::memory_order_relaxed);
        h.snapshots[count % snapshotSlots] = s;
        ref(h.snapshotCount).store(count + 1, std::memory_order_release);
    }

    // Copies frames [frame, frame + n) of output `output` (0 mix, 1..4 layers) into left/right. Returns false (and
    // writes nothing) when the app hasn't written them yet or they were overwritten.
    bool read(std::int64_t frame, int n, int output, float* left, float* right) const
    {
        auto& h = header();
        const auto written = ref(h.writePos).load(std::memory_order_acquire);
        const auto cap = static_cast<std::int64_t>(h.capacity);
        if (frame + n > written || frame < written - cap)
            return false;
        const auto mask = cap - 1;
        const int ch = 2 * juce::jlimit(0, numOutputs - 1, output);
        for (int i = 0; i < n; ++i)
        {
            const auto idx = static_cast<std::size_t>((frame + i) & mask) * numChannels;
            left[i] = data[idx + static_cast<std::size_t>(ch)];
            right[i] = data[idx + static_cast<std::size_t>(ch) + 1];
        }
        return true;
    }

    void markRead(std::int64_t frameAfter) { ref(header().readPos).store(frameAfter, std::memory_order_release); }
    void countUnderrun() { ref(header().underruns).fetch_add(1, std::memory_order_relaxed); }
    [[nodiscard]] std::int64_t heartbeat() const { return ref(header().appHeartbeat).load(std::memory_order_acquire); }
    [[nodiscard]] bool appAttached() const { return ref(header().attached).load(std::memory_order_acquire) != 0; }

    // ---- App (render thread) ----
    // Snapshots filed since `cursor` (advanced). Returns how many were copied into `out` (at most snapshotSlots; when
    // the app fell further behind than that, the oldest are skipped).
    int readSnapshots(std::int64_t& cursor, Snapshot* out, int maxOut) const
    {
        auto& h = header();
        const auto count = ref(h.snapshotCount).load(std::memory_order_acquire);
        if (count - cursor > snapshotSlots)
            cursor = count - snapshotSlots;
        int n = 0;
        while (cursor < count && n < maxOut)
        {
            out[n] = h.snapshots[cursor % snapshotSlots];
            // Still valid only if the writer hasn't lapped this slot while we copied it.
            if (ref(h.snapshotCount).load(std::memory_order_acquire) - cursor > snapshotSlots)
            {
                cursor = ref(h.snapshotCount).load(std::memory_order_acquire) - snapshotSlots + 1;
                continue;
            }
            ++cursor;
            ++n;
        }
        return n;
    }

    [[nodiscard]] std::int64_t writePos() const { return ref(header().writePos).load(std::memory_order_acquire); }
    [[nodiscard]] std::int64_t readPos() const { return ref(header().readPos).load(std::memory_order_acquire); }
    [[nodiscard]] std::int64_t underruns() const { return ref(header().underruns).load(std::memory_order_relaxed); }

    // Writes frames [writePos, writePos + n) from 10 channel pointers and publishes them.
    void write(const float* const* channels, int n)
    {
        auto& h = header();
        const auto start = ref(h.writePos).load(std::memory_order_relaxed);
        const auto mask = static_cast<std::int64_t>(h.capacity) - 1;
        for (int i = 0; i < n; ++i)
        {
            const auto idx = static_cast<std::size_t>((start + i) & mask) * numChannels;
            for (int c = 0; c < numChannels; ++c)
                data[idx + static_cast<std::size_t>(c)] = channels[c][i];
        }
        ref(h.writePos).store(start + n, std::memory_order_release);
    }

    // Moves writePos without writing (the app attaching late starts at the plugin's current frame).
    void seekWrite(std::int64_t frame) { ref(header().writePos).store(frame, std::memory_order_release); }
    void beat() { ref(header().appHeartbeat).fetch_add(1, std::memory_order_acq_rel); }
    void setAttached(bool a) { ref(header().attached).store(a ? 1 : 0, std::memory_order_release); }

private:
    bool map(const juce::File& file)
    {
        mapped = std::make_unique<juce::MemoryMappedFile>(file, juce::MemoryMappedFile::readWrite, false);
        if (mapped->getData() == nullptr || mapped->getSize() < sizeof(RingHeader))
        {
            mapped.reset();
            return false;
        }
        data = reinterpret_cast<float*>(static_cast<char*>(mapped->getData()) + sizeof(RingHeader));
        return true;
    }

    std::unique_ptr<juce::MemoryMappedFile> mapped;
    float* data = nullptr;
};
} // namespace nuvocrate::link
