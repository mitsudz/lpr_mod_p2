/**
 * checkpoint.hpp: checkpoint files for any search on this core.
 *
 * A checkpoint records a run's progress so a later run can finish it:
 *  - a format name (chosen by the problem, e.g. "hp-checkpoint") and version;
 *  - a fingerprint: problem-chosen key/value pairs naming everything that
 *    determines the results (parameters, build). A resume compares them;
 *  - the number of runs (segments) so far and their total elapsed time;
 *  - every CoreCounters field and every field of the problem's counters (any
 *    CounterSet, by name), covering exactly the work before the saved tasks;
 *  - the remaining work as Tasks (task.hpp), rebuilt on resume by replay;
 *  - `complete` (the search has finished: no tasks).
 *
 * The file is text, one item per line, in a fixed order, ending with a checksum
 * line (FNV-1a 64 of everything before it), so truncated or edited files are
 * rejected. The parser is strict: every line in place, every counter present
 * under its own name, nothing extra.
 *
 * write_atomic: write PATH.tmp, fsync it, read it back and check that it parses
 * to the same text, rename it over PATH, fsync the directory. A failure at any
 * step leaves an existing PATH untouched. (fsync and open are POSIX; everything
 * else is standard C++.)
 *
 * Ported and generalised from lpr src/checkpoint.hpp.
 **/

#pragma once

#include "../task.hpp"
#include "counters.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

namespace dfscore {

inline constexpr unsigned CHECKPOINT_FORMAT_VERSION = 1;

// Problem-chosen identification of a search: ordered key/value pairs (single words)
struct Fingerprint {
    std::vector<std::pair<std::string, std::string>> entries;

    void set(const std::string& key, const std::string& value) {
        for (auto& [k, v] : entries) {
            if (k == key) {
                v = value;
                return;
            }
        }
        entries.emplace_back(key, value);
    }

    const std::string* find(const std::string& key) const {
        for (const auto& [k, v] : entries) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    bool operator==(const Fingerprint&) const = default;
};

/*
 * The keys whose values differ between a saved and a current fingerprint (or
 * that only one of them has), as "key: saved X, now Y" lines. Keys listed in
 * `ignored` (e.g. the build commit, when explicitly allowed) are skipped.
 */
inline std::vector<std::string> fingerprint_differences(const Fingerprint& saved, const Fingerprint& now,
                                                        const std::vector<std::string>& ignored = {}) {
    std::vector<std::string> out;
    auto is_ignored = [&](const std::string& key) {
        for (const auto& k : ignored) {
            if (k == key) return true;
        }
        return false;
    };
    for (const auto& [key, value] : saved.entries) {
        if (is_ignored(key)) continue;
        const std::string* other = now.find(key);
        if (!other) out.push_back(key + ": saved " + value + ", not set now");
        else if (*other != value) out.push_back(key + ": saved " + value + ", now " + *other);
    }
    for (const auto& [key, value] : now.entries) {
        if (!is_ignored(key) && !saved.find(key)) out.push_back(key + ": not saved, now " + value);
    }
    return out;
}

template <CounterSet Problem>
struct Checkpoint {
    std::string format = "dfscore-checkpoint"; // One word
    Fingerprint fingerprint;
    std::uint64_t segments = 0;   // Runs that have contributed
    double elapsed_seconds = 0;   // Their total elapsed time
    bool complete = false;        // The search has finished (no tasks)
    CoreCounters core;
    Problem problem;
    std::vector<Task> tasks;
};

namespace checkpoint_detail {

inline std::uint64_t fnv1a(std::string_view text) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : text) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    return h;
}

inline std::string hex64(std::uint64_t v) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << v;
    return out.str();
}

inline bool is_word(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') return false;
    }
    return true;
}

// Strict decimal: digits only, no overflow
inline bool parse_u64(const std::string& text, std::uint64_t& out) {
    if (text.empty() || text.size() > 20) return false;
    std::uint64_t v = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (v > (UINT64_MAX - digit) / 10) return false;
        v = v * 10 + digit;
    }
    out = v;
    return true;
}

inline std::string format_double(double x) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.17g", x);
    return buffer;
}

// The (name, value) pairs of a counter set, in its order
template <class C>
std::vector<std::pair<std::string, std::uint64_t>> fields_of(const C& counters) {
    C copy = counters;
    std::vector<std::pair<std::string, std::uint64_t>> out;
    copy.for_each_field([&](std::string_view name, std::uint64_t& value) { out.emplace_back(std::string(name), value); });
    return out;
}

template <class C>
void assign_fields(C& counters, const std::vector<std::uint64_t>& values) {
    std::size_t i = 0;
    counters.for_each_field([&](std::string_view, std::uint64_t& value) { value = values[i++]; });
}

inline bool read_file(const std::string& path, std::string& text, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open '" + path + "'";
        return false;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        error = "cannot read '" + path + "'";
        return false;
    }
    text = buffer.str();
    return true;
}

} // namespace checkpoint_detail

// The checkpoint as text, including its checksum line. Throws if a name is not a single word.
template <CounterSet Problem>
std::string serialize(const Checkpoint<Problem>& ck) {
    using namespace checkpoint_detail;
    if (!is_word(ck.format)) throw std::invalid_argument("checkpoint: the format name must be one word");
    std::ostringstream out;
    out << ck.format << ' ' << CHECKPOINT_FORMAT_VERSION << '\n';
    out << "fingerprint " << ck.fingerprint.entries.size() << '\n';
    for (const auto& [key, value] : ck.fingerprint.entries) {
        if (!is_word(key) || !is_word(value)) {
            throw std::invalid_argument("checkpoint: fingerprint keys and values must be single words: '" + key + "'");
        }
        out << "f " << key << ' ' << value << '\n';
    }
    out << "segments " << ck.segments << '\n';
    out << "elapsed_seconds " << format_double(ck.elapsed_seconds) << '\n';
    out << "complete " << (ck.complete ? 1 : 0) << '\n';
    for (const auto& [name, value] : fields_of(ck.core)) out << "core " << name << ' ' << value << '\n';
    for (const auto& [name, value] : fields_of(ck.problem)) {
        if (!is_word(name)) throw std::invalid_argument("checkpoint: counter names must be single words");
        out << "problem " << name << ' ' << value << '\n';
    }
    out << "tasks " << ck.tasks.size() << '\n';
    for (const Task& task : ck.tasks) out << "task " << to_text(task) << '\n';
    std::string text = out.str();
    text += "checksum " + hex64(fnv1a(text)) + '\n';
    return text;
}

/*
 * Parses `text` into `ck`. The expected format name is ck.format on entry.
 * False, with a reason, if anything is out of place.
 */
template <CounterSet Problem>
bool parse(const std::string& text, Checkpoint<Problem>& ck, std::string& error) {
    using namespace checkpoint_detail;
    // Checksum: the last line covers everything before it
    const std::size_t last = text.rfind("checksum ");
    if (last == std::string::npos || (last > 0 && text[last - 1] != '\n')) {
        error = "no checksum line (truncated?)";
        return false;
    }
    const std::string body = text.substr(0, last);
    if (text.substr(last) != "checksum " + hex64(fnv1a(body)) + "\n") {
        error = "checksum mismatch (damaged or edited)";
        return false;
    }

    std::istringstream in(body);
    std::string line;
    std::size_t line_number = 0;
    auto next = [&](std::vector<std::string>& words) {
        if (!std::getline(in, line)) return false;
        ++line_number;
        words.clear();
        std::istringstream w(line);
        std::string word;
        while (w >> word) words.push_back(word);
        return true;
    };
    auto fail = [&](const std::string& why) {
        error = "line " + std::to_string(line_number) + ": " + why;
        return false;
    };
    std::vector<std::string> words;
    Checkpoint<Problem> parsed;
    parsed.format = ck.format;

    std::uint64_t number = 0;
    if (!next(words) || words.size() != 2 || words[0] != ck.format) return fail("not a '" + ck.format + "' file");
    if (!parse_u64(words[1], number) || number != CHECKPOINT_FORMAT_VERSION) return fail("unsupported version");

    if (!next(words) || words.size() != 2 || words[0] != "fingerprint" || !parse_u64(words[1], number)) {
        return fail("expected 'fingerprint N'");
    }
    for (std::uint64_t i = 0; i < number; ++i) {
        if (!next(words) || words.size() != 3 || words[0] != "f") return fail("expected 'f key value'");
        if (parsed.fingerprint.find(words[1])) return fail("fingerprint key repeated");
        parsed.fingerprint.entries.emplace_back(words[1], words[2]);
    }
    if (!next(words) || words.size() != 2 || words[0] != "segments" || !parse_u64(words[1], parsed.segments)) {
        return fail("expected 'segments N'");
    }
    if (!next(words) || words.size() != 2 || words[0] != "elapsed_seconds") return fail("expected 'elapsed_seconds X'");
    {
        char* end = nullptr;
        parsed.elapsed_seconds = std::strtod(words[1].c_str(), &end);
        if (end == words[1].c_str() || *end != '\0' || !(parsed.elapsed_seconds >= 0)) return fail("bad elapsed_seconds");
    }
    if (!next(words) || words.size() != 2 || words[0] != "complete" || !parse_u64(words[1], number) || number > 1) {
        return fail("expected 'complete 0|1'");
    }
    parsed.complete = number == 1;

    auto read_counters = [&](const char* prefix, auto& counters) {
        const auto expected = fields_of(counters);
        std::vector<std::uint64_t> values;
        for (const auto& [name, unused] : expected) {
            (void)unused;
            std::uint64_t value = 0;
            if (!next(words) || words.size() != 3 || words[0] != prefix || words[1] != name || !parse_u64(words[2], value)) {
                return fail(std::string("expected '") + prefix + " " + name + " N'");
            }
            values.push_back(value);
        }
        assign_fields(counters, values);
        return true;
    };
    if (!read_counters("core", parsed.core)) return false;
    if (!read_counters("problem", parsed.problem)) return false;

    if (!next(words) || words.size() != 2 || words[0] != "tasks" || !parse_u64(words[1], number)) {
        return fail("expected 'tasks N'");
    }
    for (std::uint64_t i = 0; i < number; ++i) {
        if (!next(words) || words.empty() || words[0] != "task") return fail("expected 'task ...'");
        Task task;
        if (!from_text(line.substr(5), task)) return fail("malformed task");
        parsed.tasks.push_back(std::move(task));
    }
    if (std::getline(in, line)) {
        ++line_number;
        return fail("unexpected text after the tasks");
    }
    if (parsed.complete != parsed.tasks.empty()) return fail("'complete' disagrees with the number of tasks");
    ck = std::move(parsed);
    return true;
}

template <CounterSet Problem>
bool load(const std::string& path, Checkpoint<Problem>& ck, std::string& error) {
    std::string text;
    if (!checkpoint_detail::read_file(path, text, error)) return false;
    if (!parse(text, ck, error)) {
        error = "'" + path + "': " + error;
        return false;
    }
    return true;
}

/*
 * Writes `ck` to `path` atomically (see the header comment). On failure `path`
 * is untouched and `error` says why.
 */
template <CounterSet Problem>
bool write_atomic(const std::string& path, const Checkpoint<Problem>& ck, std::string& error) {
    std::string text;
    try {
        text = serialize(ck);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    const std::string tmp = path + ".tmp";
    auto os_error = [&](const std::string& what) {
        error = what + " '" + tmp + "': " + std::strerror(errno);
        return false;
    };
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return os_error("cannot create");
    std::size_t written = 0;
    while (written < text.size()) {
        const ssize_t n = ::write(fd, text.data() + written, text.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            const int saved = errno;
            ::close(fd);
            errno = saved;
            return os_error("cannot write");
        }
        written += static_cast<std::size_t>(n);
    }
    if (::fsync(fd) != 0) {
        const int saved = errno;
        ::close(fd);
        errno = saved;
        return os_error("cannot fsync");
    }
    if (::close(fd) != 0) return os_error("cannot close");

    std::string back;
    Checkpoint<Problem> reparsed;
    reparsed.format = ck.format;
    if (!checkpoint_detail::read_file(tmp, back, error)) return false;
    if (back != text || !parse(back, reparsed, error) || serialize(reparsed) != text) {
        if (error.empty()) error = "read-back of '" + tmp + "' differs from what was written";
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        error = "cannot rename '" + tmp + "' to '" + path + "': " + std::strerror(errno);
        return false;
    }
    const std::size_t slash = path.rfind('/');
    const std::string dir = slash == std::string::npos ? "." : (slash == 0 ? "/" : path.substr(0, slash));
    const int dir_fd = ::open(dir.c_str(), O_RDONLY);
    if (dir_fd >= 0) { // Best effort: makes the rename durable
        ::fsync(dir_fd);
        ::close(dir_fd);
    }
    return true;
}

// True if `path` can be written (creates and removes path + ".tmp"), else false with a reason
inline bool check_writable(const std::string& path, std::string& error) {
    const std::string tmp = path + ".tmp";
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        error = "cannot create '" + tmp + "': " + std::strerror(errno);
        return false;
    }
    ::close(fd);
    std::remove(tmp.c_str());
    return true;
}

} // namespace dfscore
