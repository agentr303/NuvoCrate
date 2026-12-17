#pragma once

// The words a sample file carries about itself: genre, title, artist, comment. Read from the file's headers only (no
// audio is decoded), so a whole library is read in a minute or two:
//  - WAV: the LIST INFO chunk (IGNR, INAM, IART, ICMT; also GENR, which some tools write) and an ID3v2 tag in an
//    "id3 " / "ID3 " chunk, wherever in the file the chunks are;
//  - AIFF: an "ID3 " chunk, NAME and ANNO;
//  - MP3 (and anything else starting with one): an ID3v2 tag (TCON, TIT2, TPE1, COMM; v2.2, v2.3 and v2.4);
//  - FLAC and Ogg Vorbis: the Vorbis comment (GENRE, TITLE, ARTIST, COMMENT).
// Where two disagree, ID3 and Vorbis comments win over INFO. The file is opened read-only and never written.

#include <juce_core/juce_core.h>

namespace nuvo::analysis
{
struct TextMetadata
{
    juce::String genre, title, artist, comment;
    [[nodiscard]] bool isEmpty() const { return genre.isEmpty() && title.isEmpty() && artist.isEmpty() && comment.isEmpty(); }
};

TextMetadata readTextMetadata(const juce::File& file);

// The parsers on their own (tests): an ID3v2 tag from its first byte ("ID3..."), and a Vorbis comment block's body.
void parseId3v2(const juce::MemoryBlock& tag, TextMetadata& out);
void parseVorbisComment(const void* data, size_t size, TextMetadata& out);
} // namespace nuvo::analysis
