#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oorin::stt {

// Wall-clock time in Unix epoch milliseconds. We deliberately use an integer
// instead of std::chrono::sys_time because the toolchain baseline is MSVC 2019.
using EpochMs = std::int64_t;

struct Timestamp {
    EpochMs unix_ms = 0;

    friend bool operator==(const Timestamp & a, const Timestamp & b) noexcept {
        return a.unix_ms == b.unix_ms;
    }
    friend bool operator!=(const Timestamp & a, const Timestamp & b) noexcept {
        return !(a == b);
    }
    friend bool operator<(const Timestamp & a, const Timestamp & b) noexcept {
        return a.unix_ms < b.unix_ms;
    }
    friend bool operator<=(const Timestamp & a, const Timestamp & b) noexcept {
        return a.unix_ms <= b.unix_ms;
    }
    friend bool operator>(const Timestamp & a, const Timestamp & b) noexcept {
        return a.unix_ms > b.unix_ms;
    }
    friend bool operator>=(const Timestamp & a, const Timestamp & b) noexcept {
        return a.unix_ms >= b.unix_ms;
    }
};

// ISO 8601 UTC with millisecond precision, e.g. 2026-12-25T12:00:01.234+00:00.
std::string format_iso8601(Timestamp value);

struct Speaker {
    std::string id;
    std::string name;
};

struct Word {
    std::string text;
    Timestamp start;
    Timestamp end;
    float confidence = 0.0f;
};

struct StreamFormat {
    int sample_rate = 16000;
    int channels = 1;

    bool operator==(const StreamFormat & other) const noexcept {
        return sample_rate == other.sample_rate && channels == other.channels;
    }
};

struct StreamInfo {
    // Engine-wide unique key. The ingest server derives it from the connection
    // and the wire stream id.
    std::string key;
    Speaker speaker;
    StreamFormat format;
    Timestamp start_time;
};

// The full committed state of a stream. AudioCppSession and ScriptedSession
// both publish this shape; the balloonizer never has to merge deltas.
struct AsrUpdate {
    std::vector<Word> words;
    std::string committed_text;
    std::optional<std::string> provisional_text;
    bool final = false;
};

struct Balloon {
    std::string id;
    Speaker speaker;
    Timestamp first_word;
    Timestamp last_word_end;
    std::string text;
    std::uint64_t revision = 1;
    bool final = false;
    // Gap between the end of this speaker's previous balloon and first_word.
    // Infinity for the first balloon of a stream. Used only for ordering.
    std::int64_t silence_before_ms = std::numeric_limits<std::int64_t>::max();
};

struct BalloonConfig {
    std::int64_t silence_gap_ms = 3000;
    int max_sentences = 3;
    std::string language = "nl";
};

// Maps a sample span on a stream's input clock to absolute wall-clock time.
Word make_word(const StreamInfo & stream, std::string text,
               std::int64_t start_sample, std::int64_t end_sample,
               float confidence = 0.0f);

std::string normalize_whitespace(std::string_view text);
bool language_uses_spaces(std::string_view language) noexcept;
std::string join_words(const std::vector<Word> & words, std::size_t first,
                       std::size_t last, std::string_view language);

} // namespace oorin::stt
