#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace nevo::audio
{
// A warp map (LOOP_EDITOR_PLAN.md W1): which source second plays at which content beat. Shared by the loop player's
// editor and, later, the deck's grid (DECK_TEMPO_PLAN.md DT1b). Pure value type.
//
// Markers are {beat, seconds}: `beat` is the clip's content beat (0 = its 1.1, may be negative), `seconds` a time in
// the audio file. The map is linear between markers and carries on past the first and last at the nearest segment's
// rate, so it covers all of time. Rules, always true of a WarpMap: 2..maxMarkers markers, strictly increasing in both
// (beats by more than 1e-9, seconds by at least minGapSeconds), every segment between minBpm and maxBpm, all finite.
//
// Edits are pure: each returns a new map, or this one unchanged when the result would break a rule (it never repairs a
// map after the fact). Allocation: the edits and fromMarkers allocate (message thread); sAt / beatAt / the queries
// don't, so the audio thread can read a published map.
class WarpMap
{
public:
    struct Marker
    {
        double beat = 0.0;
        double seconds = 0.0;
        bool operator==(const Marker&) const = default;
    };

    static constexpr int maxMarkers = 512;
    static constexpr double minGapSeconds = 0.001;
    static constexpr double minBpm = 20.0;
    static constexpr double maxBpm = 999.0;

    // 120 BPM from the file's start.
    WarpMap() : markers { { 0.0, 0.0 }, { 4.0, 2.0 } } {}

    // One tempo: content beat 0 at `firstSeconds`; the second marker at the end of the file, or one bar on when the
    // length isn't known (durationSeconds <= firstSeconds). An out-of-range tempo is taken as 120 BPM.
    [[nodiscard]] static WarpMap straight(double bpm, double firstSeconds, double durationSeconds)
    {
        if (! std::isfinite(bpm) || bpm < minBpm || bpm > maxBpm)
            bpm = 120.0;
        if (! std::isfinite(firstSeconds))
            firstSeconds = 0.0;

        const double spb = 60.0 / bpm;
        double endSeconds = std::isfinite(durationSeconds) ? durationSeconds : 0.0;
        if (endSeconds - firstSeconds < minGapSeconds)
            endSeconds = firstSeconds + 4.0 * spb;

        WarpMap map;
        map.markers = { { 0.0, firstSeconds }, { (endSeconds - firstSeconds) / spb, endSeconds } };
        return map;
    }

    // The map these markers make (sorted by beat first), or `fallback` when they break a rule.
    [[nodiscard]] static WarpMap fromMarkers(std::vector<Marker> list, const WarpMap& fallback = {})
    {
        std::sort(list.begin(), list.end(), [](const Marker& a, const Marker& b) { return a.beat < b.beat; });
        if (! isValid(list))
            return fallback;
        WarpMap map;
        map.markers = std::move(list);
        return map;
    }

    [[nodiscard]] static bool isValid(const std::vector<Marker>& list)
    {
        const auto n = list.size();
        if (n < 2 || n > static_cast<std::size_t>(maxMarkers))
            return false;
        for (const auto& m : list)
            if (! std::isfinite(m.beat) || ! std::isfinite(m.seconds))
                return false;
        for (std::size_t i = 0; i + 1 < n; ++i)
        {
            const double db = list[i + 1].beat - list[i].beat;
            const double ds = list[i + 1].seconds - list[i].seconds;
            if (db <= 1.0e-9 || ds < minGapSeconds * (1.0 - tolerance))
                return false;
            const double tempo = 60.0 * db / ds;
            if (tempo < minBpm * (1.0 - tolerance) || tempo > maxBpm * (1.0 + tolerance))
                return false;
        }
        return true;
    }

    // ---- Queries (no allocation) ----
    [[nodiscard]] int numMarkers() const { return static_cast<int>(markers.size()); }
    [[nodiscard]] const std::vector<Marker>& getMarkers() const { return markers; }
    [[nodiscard]] const Marker& marker(int index) const { return markers[static_cast<std::size_t>(index)]; }

    // The segment [i, i + 1] holding `beat` (0 before the first marker, the last segment after the last).
    [[nodiscard]] int segmentAtBeat(double beat) const
    {
        return segmentOf(beat, [](const Marker& m) { return m.beat; });
    }
    [[nodiscard]] int segmentAtSeconds(double seconds) const
    {
        return segmentOf(seconds, [](const Marker& m) { return m.seconds; });
    }

    // Source seconds at a content beat, and the inverse; exact inverses of each other.
    [[nodiscard]] double sAt(double beat) const
    {
        const auto i = static_cast<std::size_t>(segmentAtBeat(beat));
        const auto& a = markers[i];
        const auto& b = markers[i + 1];
        return a.seconds + (beat - a.beat) * (b.seconds - a.seconds) / (b.beat - a.beat);
    }
    [[nodiscard]] double beatAt(double seconds) const
    {
        const auto i = static_cast<std::size_t>(segmentAtSeconds(seconds));
        const auto& a = markers[i];
        const auto& b = markers[i + 1];
        return a.beat + (seconds - a.seconds) * (b.beat - a.beat) / (b.seconds - a.seconds);
    }

    [[nodiscard]] double segmentBpm(int segment) const
    {
        const auto i = static_cast<std::size_t>(std::clamp(segment, 0, numMarkers() - 2));
        return 60.0 * (markers[i + 1].beat - markers[i].beat) / (markers[i + 1].seconds - markers[i].seconds);
    }
    [[nodiscard]] double bpmAtBeat(double beat) const { return segmentBpm(segmentAtBeat(beat)); }
    [[nodiscard]] double bpmAtSeconds(double seconds) const { return segmentBpm(segmentAtSeconds(seconds)); }

    // True when every segment runs at `bpm` (within `relative`): the map is one straight tempo.
    [[nodiscard]] bool isStraightAt(double bpm, double relative = 1.0e-6) const
    {
        for (int i = 0; i + 1 < numMarkers(); ++i)
            if (std::abs(segmentBpm(i) - bpm) > bpm * relative)
                return false;
        return true;
    }

    bool operator==(const WarpMap&) const = default;

    // ---- Edits (pure; unchanged when the result would break a rule) ----

    // A marker at `beat` where the map already puts it: the map doesn't move, there's a handle there.
    [[nodiscard]] WarpMap addAtBeat(double beat) const { return inserted({ beat, sAt(beat) }); }
    // A marker at a source second (snapping a new marker to a transient).
    [[nodiscard]] WarpMap addAtSeconds(double seconds) const { return inserted({ beatAt(seconds), seconds }); }

    // Moves marker `index` to `beat`, keeping its source second: its two segments stretch. Clamped so that neither
    // neighbouring segment leaves minBpm..maxBpm.
    [[nodiscard]] WarpMap moveBeat(int index, double beat) const
    {
        if (! inRange(index) || ! std::isfinite(beat))
            return *this;
        const auto i = static_cast<std::size_t>(index);
        double lo = -1.0e300, hi = 1.0e300;
        if (i > 0)
        {
            const auto& prev = markers[i - 1];
            const double ds = markers[i].seconds - prev.seconds;
            lo = std::max(lo, prev.beat + ds * minBpm / 60.0);
            hi = std::min(hi, prev.beat + ds * maxBpm / 60.0);
        }
        if (i + 1 < markers.size())
        {
            const auto& next = markers[i + 1];
            const double ds = next.seconds - markers[i].seconds;
            lo = std::max(lo, next.beat - ds * maxBpm / 60.0);
            hi = std::min(hi, next.beat - ds * minBpm / 60.0);
        }
        if (lo > hi)
            return *this;
        auto list = markers;
        list[i].beat = std::clamp(beat, lo, hi);
        return validOr(std::move(list));
    }

    // Moves marker `index`'s source second, keeping its beat ("slide the audio under the marker"). Clamped the same
    // way, and to minGapSeconds from its neighbours.
    [[nodiscard]] WarpMap moveSeconds(int index, double seconds) const
    {
        if (! inRange(index) || ! std::isfinite(seconds))
            return *this;
        const auto i = static_cast<std::size_t>(index);
        double lo = -1.0e300, hi = 1.0e300;
        if (i > 0)
        {
            const auto& prev = markers[i - 1];
            const double db = markers[i].beat - prev.beat;
            lo = std::max(lo, prev.seconds + std::max(minGapSeconds, 60.0 * db / maxBpm));
            hi = std::min(hi, prev.seconds + 60.0 * db / minBpm);
        }
        if (i + 1 < markers.size())
        {
            const auto& next = markers[i + 1];
            const double db = next.beat - markers[i].beat;
            lo = std::max(lo, next.seconds - 60.0 * db / minBpm);
            hi = std::min(hi, next.seconds - std::max(minGapSeconds, 60.0 * db / maxBpm));
        }
        if (lo > hi)
            return *this;
        auto list = markers;
        list[i].seconds = std::clamp(seconds, lo, hi);
        return validOr(std::move(list));
    }

    // Removes marker `index`; a map always keeps two, and the merged segment must stay in range.
    [[nodiscard]] WarpMap remove(int index) const
    {
        if (! inRange(index) || numMarkers() <= 2)
            return *this;
        auto list = markers;
        list.erase(list.begin() + index);
        return validOr(std::move(list));
    }

    // Keeps markers 0..index and drops the rest: past `index` the map runs on at the tempo of the segment before it.
    [[nodiscard]] WarpMap warpFromHere(int index) const
    {
        if (index < 1 || ! inRange(index) || index == numMarkers() - 1)
            return *this;
        auto list = markers;
        list.resize(static_cast<std::size_t>(index) + 1);
        return validOr(std::move(list));
    }

    // Sets segment `segment`'s tempo: marker `segment` and the audio under it stay; marker segment + 1 and every later
    // marker move by the same number of beats (so the later segments keep their tempos).
    [[nodiscard]] WarpMap setSegmentBpm(int segment, double bpm) const
    {
        if (segment < 0 || segment > numMarkers() - 2 || ! std::isfinite(bpm) || bpm < minBpm || bpm > maxBpm)
            return *this;
        const auto i = static_cast<std::size_t>(segment);
        const double newBeat = markers[i].beat + bpm * (markers[i + 1].seconds - markers[i].seconds) / 60.0;
        const double shift = newBeat - markers[i + 1].beat;
        auto list = markers;
        for (std::size_t k = i + 1; k < list.size(); ++k)
            list[k].beat += shift;
        list[i + 1].beat = newBeat; // exact for the edited segment
        return validOr(std::move(list));
    }

    // Shifts every beat so that source second `seconds` becomes beat 0 (SET 1).
    [[nodiscard]] WarpMap setDownbeat(double seconds) const
    {
        if (! std::isfinite(seconds))
            return *this;
        const double shift = -beatAt(seconds);
        auto list = markers;
        for (auto& m : list)
            m.beat += shift;
        return validOr(std::move(list));
    }

    // Moves every marker by `deltaSeconds`: the whole grid slides under the audio (the deck's grid nudge).
    [[nodiscard]] WarpMap shifted(double deltaSeconds) const
    {
        if (! std::isfinite(deltaSeconds))
            return *this;
        auto list = markers;
        for (auto& m : list)
            m.seconds += deltaSeconds;
        return validOr(std::move(list));
    }

    // The deck's +B: the beat nearest `seconds` is pinned there and the map runs on from it at `bpm`. The beat before it
    // stays where it is, so every earlier beat stays put and the correction happens within that one beat; later markers
    // go (re-laid at `bpm`).
    [[nodiscard]] WarpMap pinnedForward(double seconds, double bpm) const
    {
        if (! std::isfinite(seconds) || ! std::isfinite(bpm) || bpm < minBpm || bpm > maxBpm)
            return *this;
        const double beat = std::round(beatAt(seconds));
        std::vector<Marker> list;
        list.reserve(markers.size() + 3);
        for (const auto& m : markers)
            if (m.beat < beat - 1.0 - 1.0e-9)
                list.push_back(m);
        list.push_back({ beat - 1.0, sAt(beat - 1.0) });
        list.push_back({ beat, seconds });
        list.push_back({ beat + 1.0, seconds + 60.0 / bpm });
        return validOr(std::move(list));
    }

    // One tempo through the map's beat 0 at `bpm` (STRAIGHT): beat 1 stays where it is, the end stays the last marker's
    // second.
    [[nodiscard]] WarpMap straightened(double bpm) const
    {
        return straight(bpm, sAt(0.0), std::max(markers.back().seconds, sAt(0.0) + minGapSeconds));
    }

private:
    static constexpr double tolerance = 1.0e-9; // relative slack for values clamped onto a rule's boundary

    std::vector<Marker> markers;

    template <typename Key>
    [[nodiscard]] int segmentOf(double value, Key key) const
    {
        const int n = numMarkers();
        if (value <= key(markers.front()))
            return 0;
        if (value >= key(markers.back()))
            return n - 2;
        // The last marker at or before `value`.
        const auto it = std::upper_bound(markers.begin(), markers.end(), value,
                                         [&key](double v, const Marker& m) { return v < key(m); });
        return std::clamp(static_cast<int>(it - markers.begin()) - 1, 0, n - 2);
    }

    [[nodiscard]] bool inRange(int index) const { return index >= 0 && index < numMarkers(); }

    [[nodiscard]] WarpMap inserted(Marker m) const
    {
        if (! std::isfinite(m.beat) || ! std::isfinite(m.seconds))
            return *this;
        auto list = markers;
        const auto at = std::upper_bound(list.begin(), list.end(), m.beat,
                                         [](double b, const Marker& k) { return b < k.beat; });
        list.insert(at, m);
        return validOr(std::move(list));
    }

    [[nodiscard]] WarpMap validOr(std::vector<Marker> list) const
    {
        if (! isValid(list))
            return *this;
        WarpMap map;
        map.markers = std::move(list);
        return map;
    }
};
} // namespace nevo::audio
