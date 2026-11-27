/**
 * message.hpp: what nodes (ranks) of a distributed search send each other.
 *
 * A Message is a kind, three integer fields, a list of Tasks and a list of
 * integers (for statistics). The wire format is text, so a message can be
 * printed or logged as it is:
 *
 *     <kind> <a> <b> <c> <epoch> <number of tasks> <number of values>\n
 *     <one task per line, task.hpp's to_text>\n ...
 *     <values separated by spaces>\n
 *
 * Statistics travel as the values of every field of CoreCounters and of the
 * problem's CounterSet, in for_each_field order (encode_counters /
 * decode_counters), so this layer never needs to know a problem's counters.
 *
 * Only the strategies (strategies.hpp) give the kinds and fields a meaning,
 * except `epoch`, which the driver (distributed_run.hpp) sets on every message
 * it sends: the number of checkpoint collections the sender had finished. It
 * tells a paused rank whether a message was sent before the collection's cut.
 **/

#pragma once

#include "../misc_tooling/counters.hpp"
#include "../task.hpp"

#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dfscore {

struct Message {
    std::uint32_t kind = 0;
    std::uint64_t a = 0, b = 0, c = 0;
    std::uint64_t epoch = 0;
    std::vector<Task> tasks;
    std::vector<std::uint64_t> values;

    Message() = default;
    explicit Message(std::uint32_t k, std::uint64_t a_ = 0, std::uint64_t b_ = 0, std::uint64_t c_ = 0,
                     std::vector<Task> tasks_ = {}, std::vector<std::uint64_t> values_ = {})
        : kind(k), a(a_), b(b_), c(c_), tasks(std::move(tasks_)), values(std::move(values_)) {}
};

inline std::string encode(const Message& m) {
    std::ostringstream out;
    out << m.kind << ' ' << m.a << ' ' << m.b << ' ' << m.c << ' ' << m.epoch << ' ' << m.tasks.size() << ' '
        << m.values.size() << '\n';
    for (const Task& t : m.tasks) out << to_text(t) << '\n';
    for (std::size_t i = 0; i < m.values.size(); ++i) out << (i ? " " : "") << m.values[i];
    out << '\n';
    return out.str();
}

inline std::optional<Message> decode(std::string_view bytes) {
    std::istringstream in{std::string(bytes)};
    Message m;
    std::size_t tasks = 0, values = 0;
    std::string line;
    if (!std::getline(in, line)) return std::nullopt;
    {
        std::istringstream header(line);
        if (!(header >> m.kind >> m.a >> m.b >> m.c >> m.epoch >> tasks >> values)) return std::nullopt;
    }
    for (std::size_t i = 0; i < tasks; ++i) {
        Task t;
        if (!std::getline(in, line) || !from_text(line, t)) return std::nullopt;
        m.tasks.push_back(std::move(t));
    }
    if (!std::getline(in, line)) return std::nullopt;
    std::istringstream numbers(line);
    for (std::size_t i = 0; i < values; ++i) {
        std::uint64_t v = 0;
        if (!(numbers >> v)) return std::nullopt;
        m.values.push_back(v);
    }
    return m;
}

// Every field of `core`, then every field of `problem`
template <CounterSet Problem>
std::vector<std::uint64_t> encode_counters(const CoreCounters& core, const Problem& problem) {
    std::vector<std::uint64_t> out;
    CoreCounters c = core;
    Problem p = problem;
    c.for_each_field([&](std::string_view, std::uint64_t& v) { out.push_back(v); });
    p.for_each_field([&](std::string_view, std::uint64_t& v) { out.push_back(v); });
    return out;
}

// The inverse; false if the number of values does not match
template <CounterSet Problem>
bool decode_counters(const std::vector<std::uint64_t>& values, CoreCounters& core, Problem& problem) {
    std::size_t needed = 0;
    {
        CoreCounters c;
        Problem p;
        c.for_each_field([&](std::string_view, std::uint64_t&) { ++needed; });
        p.for_each_field([&](std::string_view, std::uint64_t&) { ++needed; });
    }
    if (values.size() != needed) return false;
    std::size_t i = 0;
    core = CoreCounters{};
    problem = Problem{};
    core.for_each_field([&](std::string_view, std::uint64_t& v) { v = values[i++]; });
    problem.for_each_field([&](std::string_view, std::uint64_t& v) { v = values[i++]; });
    return true;
}

} // namespace dfscore
