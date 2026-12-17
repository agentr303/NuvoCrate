#include <nuvo/analysis/TextMetadata.h>

#include <algorithm>
#include <cstring>

namespace nuvo::analysis
{
namespace
{
constexpr size_t maxBlock = 1 << 20; // a tag or chunk bigger than this is skipped (cover art, not words)

juce::uint32 le32(const juce::uint8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<juce::uint32>(p[3]) << 24); }
juce::uint32 be32(const juce::uint8* p) { return (static_cast<juce::uint32>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
juce::uint32 syncsafe(const juce::uint8* p) { return ((p[0] & 0x7fu) << 21) | ((p[1] & 0x7fu) << 14) | ((p[2] & 0x7fu) << 7) | (p[3] & 0x7fu); }

juce::String latin1(const juce::uint8* p, size_t n)
{
    juce::String s;
    s.preallocateBytes(n + 1);
    for (size_t i = 0; i < n && p[i] != 0; ++i)
        s << juce::String::charToString(static_cast<juce::juce_wchar>(p[i]));
    return s;
}

juce::String utf8(const juce::uint8* p, size_t n)
{
    size_t len = 0;
    while (len < n && p[len] != 0)
        ++len;
    return juce::String::fromUTF8(reinterpret_cast<const char*>(p), static_cast<int>(len));
}

juce::String utf16(const juce::uint8* p, size_t n, bool bigEndian)
{
    if (n >= 2 && ((p[0] == 0xff && p[1] == 0xfe) || (p[0] == 0xfe && p[1] == 0xff)))
    {
        bigEndian = p[0] == 0xfe;
        p += 2;
        n -= 2;
    }
    juce::String s;
    for (size_t i = 0; i + 1 < n; i += 2)
    {
        auto c = static_cast<juce::juce_wchar>(bigEndian ? (p[i] << 8) | p[i + 1] : p[i] | (p[i + 1] << 8));
        if (c == 0)
            break;
        if (c >= 0xd800 && c < 0xdc00 && i + 3 < n) // a surrogate pair
        {
            const auto lo = static_cast<juce::juce_wchar>(bigEndian ? (p[i + 2] << 8) | p[i + 3] : p[i + 2] | (p[i + 3] << 8));
            c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
            i += 2;
        }
        s << juce::String::charToString(c);
    }
    return s;
}

// An ID3 text frame's body: an encoding byte, then the text (v2.4 may hold several values, separated by nulls: the
// first is taken, or for TCON all of them, joined with " / ").
juce::String id3Text(const juce::uint8* p, size_t n, bool allValues)
{
    if (n < 2)
        return {};
    const int enc = p[0];
    ++p;
    --n;
    juce::StringArray values;
    const size_t unit = (enc == 1 || enc == 2) ? 2 : 1;
    size_t start = 0;
    for (size_t i = 0;; i += unit)
    {
        const bool atEnd = i >= n;
        const bool terminator = ! atEnd && (unit == 1 ? p[i] == 0 : (i + 1 < n && p[i] == 0 && p[i + 1] == 0));
        if (! atEnd && ! terminator)
            continue;
        const size_t len = std::min(i, n) - start;
        const auto* q = p + start;
        const juce::String v = enc == 0 ? latin1(q, len) : enc == 3 ? utf8(q, len) : utf16(q, len, enc == 2);
        if (v.trim().isNotEmpty())
            values.add(v.trim());
        start = i + unit;
        if (atEnd || (! allValues && ! values.isEmpty()))
            break;
    }
    return values.joinIntoString(" / ");
}

void setIfEmpty(juce::String& field, const juce::String& value)
{
    if (field.isEmpty() && value.trim().isNotEmpty())
        field = value.trim();
}

void parseInfo(const juce::uint8* p, size_t n, TextMetadata& info) // the body of LIST/INFO, after "INFO"
{
    for (size_t i = 0; i + 8 <= n;)
    {
        const juce::String id(reinterpret_cast<const char*>(p + i), 4);
        const size_t size = le32(p + i + 4);
        if (size > n - i - 8)
            break;
        const auto value = utf8(p + i + 8, size).trim();
        if (id == "IGNR" || id == "GENR")
            setIfEmpty(info.genre, value);
        else if (id == "INAM")
            setIfEmpty(info.title, value);
        else if (id == "IART")
            setIfEmpty(info.artist, value);
        else if (id == "ICMT")
            setIfEmpty(info.comment, value);
        i += 8 + size + (size & 1);
    }
}

bool readBlock(juce::InputStream& in, size_t size, juce::MemoryBlock& out)
{
    out.setSize(size);
    return in.read(out.getData(), static_cast<int>(size)) == static_cast<int>(size);
}

// ID3 and Vorbis fields win over INFO: fill the rest from INFO afterwards.
void merge(TextMetadata& out, const TextMetadata& weaker)
{
    setIfEmpty(out.genre, weaker.genre);
    setIfEmpty(out.title, weaker.title);
    setIfEmpty(out.artist, weaker.artist);
    setIfEmpty(out.comment, weaker.comment);
}

void readRiff(juce::FileInputStream& in, TextMetadata& out)
{
    TextMetadata info;
    juce::int64 pos = 12;
    const auto total = in.getTotalLength();
    for (int chunks = 0; chunks < 512 && pos + 8 <= total; ++chunks)
    {
        juce::uint8 h[8];
        if (! in.setPosition(pos) || in.read(h, 8) != 8)
            break;
        const juce::String id(reinterpret_cast<const char*>(h), 4);
        const juce::uint32 size = le32(h + 4);
        if (size == 0xffffffffu) // RF64's data: its size is elsewhere; nothing readable after it here
            break;
        const bool id3 = id == "id3 " || id == "ID3 ";
        if ((id == "LIST" && size >= 4 && size <= maxBlock) || (id3 && size >= 10))
        {
            juce::MemoryBlock b; // an ID3 tag with cover art: its first megabyte (the words come first)
            const size_t want = std::min<size_t>(size, maxBlock);
            if (! readBlock(in, want, b))
                break;
            const auto* d = static_cast<const juce::uint8*>(b.getData());
            if (id == "LIST" && juce::String(reinterpret_cast<const char*>(d), 4) == "INFO")
                parseInfo(d + 4, want - 4, info);
            else if (id3)
                parseId3v2(b, out);
        }
        pos += 8 + static_cast<juce::int64>(size) + (size & 1);
    }
    merge(out, info);
}

void readAiff(juce::FileInputStream& in, TextMetadata& out)
{
    TextMetadata aiff;
    juce::int64 pos = 12;
    const auto total = in.getTotalLength();
    for (int chunks = 0; chunks < 512 && pos + 8 <= total; ++chunks)
    {
        juce::uint8 h[8];
        if (! in.setPosition(pos) || in.read(h, 8) != 8)
            break;
        const juce::String id(reinterpret_cast<const char*>(h), 4);
        const juce::uint32 size = be32(h + 4);
        if ((id == "ID3 " || id == "id3 " || id == "NAME" || id == "ANNO") && size > 0)
        {
            juce::MemoryBlock b;
            const size_t want = std::min<size_t>(size, maxBlock);
            if (! readBlock(in, want, b))
                break;
            const auto* d = static_cast<const juce::uint8*>(b.getData());
            if (id == "NAME")
                setIfEmpty(aiff.title, latin1(d, want));
            else if (id == "ANNO")
                setIfEmpty(aiff.comment, latin1(d, want));
            else
                parseId3v2(b, out);
        }
        pos += 8 + static_cast<juce::int64>(size) + (size & 1);
    }
    merge(out, aiff);
}

void readFlac(juce::FileInputStream& in, TextMetadata& out, juce::int64 start = 0) // `start`: where "fLaC" is
{
    juce::int64 pos = start + 4;
    for (int blocks = 0; blocks < 64; ++blocks)
    {
        juce::uint8 h[4];
        if (! in.setPosition(pos) || in.read(h, 4) != 4)
            return;
        const bool last = (h[0] & 0x80) != 0;
        const int type = h[0] & 0x7f;
        const size_t size = (static_cast<size_t>(h[1]) << 16) | (h[2] << 8) | h[3];
        if (type == 4 && size <= maxBlock)
        {
            juce::MemoryBlock b;
            if (readBlock(in, size, b))
                parseVorbisComment(b.getData(), size, out);
            return;
        }
        if (last)
            return;
        pos += 4 + static_cast<juce::int64>(size);
    }
}

void readOgg(juce::FileInputStream& in, TextMetadata& out)
{
    // The comment header is the second packet, within the first pages: find "\x03vorbis" and parse what follows.
    juce::MemoryBlock head;
    in.setPosition(0);
    head.setSize(static_cast<size_t>(std::min<juce::int64>(in.getTotalLength(), 128 * 1024)));
    const auto got = in.read(head.getData(), static_cast<int>(head.getSize()));
    const auto* d = static_cast<const juce::uint8*>(head.getData());
    for (int i = 0; i + 7 < got; ++i)
        if (d[i] == 3 && std::memcmp(d + i + 1, "vorbis", 6) == 0)
        {
            parseVorbisComment(d + i + 7, static_cast<size_t>(got - i - 7), out);
            return;
        }
}
} // namespace

void parseId3v2(const juce::MemoryBlock& tag, TextMetadata& out)
{
    const auto* d = static_cast<const juce::uint8*>(tag.getData());
    const size_t n = tag.getSize();
    if (n < 10 || std::memcmp(d, "ID3", 3) != 0)
        return;
    const int major = d[3];
    const int flags = d[5];
    const size_t size = std::min<size_t>(syncsafe(d + 6), n - 10);
    if (major < 2 || major > 4 || (flags & 0x80) != 0) // unsynchronised tags are rare in samples: skipped
        return;
    size_t i = 10;
    if ((flags & 0x40) != 0 && major >= 3) // an extended header
        i += major == 4 ? syncsafe(d + 10) : be32(d + 10) + 4; // v2.4 counts its size field, v2.3 doesn't
    const size_t end = 10 + size;
    const size_t headerSize = major == 2 ? 6 : 10;
    while (i + headerSize <= end)
    {
        if (d[i] == 0)
            break; // padding
        juce::String id;
        size_t frameSize = 0;
        if (major == 2)
        {
            id = juce::String(reinterpret_cast<const char*>(d + i), 3);
            frameSize = (static_cast<size_t>(d[i + 3]) << 16) | (d[i + 4] << 8) | d[i + 5];
        }
        else
        {
            id = juce::String(reinterpret_cast<const char*>(d + i), 4);
            frameSize = major == 4 ? syncsafe(d + i + 4) : be32(d + i + 4);
        }
        i += headerSize;
        if (frameSize > end - i)
            break;
        const auto* body = d + i;
        if (id == "TCON" || id == "TCO")
            setIfEmpty(out.genre, id3Text(body, frameSize, true));
        else if (id == "TIT2" || id == "TT2")
            setIfEmpty(out.title, id3Text(body, frameSize, false));
        else if (id == "TPE1" || id == "TP1")
            setIfEmpty(out.artist, id3Text(body, frameSize, false));
        else if ((id == "COMM" || id == "COM") && frameSize > 4)
        {
            // encoding, 3-byte language, a short description, then the text
            const int enc = body[0];
            const size_t unit = (enc == 1 || enc == 2) ? 2 : 1;
            size_t k = 4;
            while (k + unit <= frameSize && ! (body[k] == 0 && (unit == 1 || body[k + 1] == 0)))
                k += unit;
            k += unit;
            if (k < frameSize)
            {
                juce::MemoryBlock t;
                t.append(&body[0], 1);
                t.append(body + k, frameSize - k);
                setIfEmpty(out.comment, id3Text(static_cast<const juce::uint8*>(t.getData()), t.getSize(), false));
            }
        }
        i += frameSize;
    }
}

void parseVorbisComment(const void* data, size_t size, TextMetadata& out)
{
    const auto* d = static_cast<const juce::uint8*>(data);
    if (size < 8)
        return;
    size_t i = 0;
    const size_t vendor = le32(d);
    i += 4 + vendor;
    if (i + 4 > size)
        return;
    const size_t count = le32(d + i);
    i += 4;
    for (size_t c = 0; c < count && i + 4 <= size; ++c)
    {
        const size_t len = le32(d + i);
        i += 4;
        if (len > size - i)
            return;
        const auto entry = juce::String::fromUTF8(reinterpret_cast<const char*>(d + i), static_cast<int>(len));
        i += len;
        const auto key = entry.upToFirstOccurrenceOf("=", false, false).toUpperCase();
        const auto value = entry.fromFirstOccurrenceOf("=", false, false);
        if (key == "GENRE")
            out.genre = out.genre.isEmpty() ? value.trim() : out.genre + " / " + value.trim();
        else if (key == "TITLE")
            setIfEmpty(out.title, value);
        else if (key == "ARTIST")
            setIfEmpty(out.artist, value);
        else if (key == "COMMENT" || key == "DESCRIPTION")
            setIfEmpty(out.comment, value);
    }
}

TextMetadata readTextMetadata(const juce::File& file)
{
    TextMetadata out;
    juce::FileInputStream in(file);
    if (! in.openedOk())
        return out;
    juce::uint8 h[12] {};
    if (in.read(h, 12) < 4)
        return out;
    if (std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVE", 4) == 0)
        readRiff(in, out);
    else if (std::memcmp(h, "FORM", 4) == 0 && (std::memcmp(h + 8, "AIFF", 4) == 0 || std::memcmp(h + 8, "AIFC", 4) == 0))
        readAiff(in, out);
    else if (std::memcmp(h, "fLaC", 4) == 0)
        readFlac(in, out);
    else if (std::memcmp(h, "OggS", 4) == 0)
        readOgg(in, out);
    else if (std::memcmp(h, "ID3", 3) == 0 && in.getTotalLength() >= 10)
    {
        const size_t size = 10 + syncsafe(h + 6);
        juce::MemoryBlock b;
        if (in.setPosition(0) && readBlock(in, std::min(size, maxBlock), b))
            parseId3v2(b, out);
        juce::uint8 f[4];
        if (in.setPosition(static_cast<juce::int64>(size)) && in.read(f, 4) == 4 && std::memcmp(f, "fLaC", 4) == 0)
        {
            TextMetadata flac; // a FLAC with an ID3 tag in front: its own comment wins
            readFlac(in, flac, static_cast<juce::int64>(size));
            merge(flac, out);
            out = flac;
        }
    }
    return out;
}
} // namespace nuvo::analysis
