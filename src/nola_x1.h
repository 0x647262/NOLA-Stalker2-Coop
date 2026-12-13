#pragma once
// Pure reader for NOLA's '#TAG:payload' strings (the x1 text a peer sends and the lanes it is split into).
//
// A frame starts at a header "#" + [A-Z][A-Z0-9]* + ":". Text before the first header is the lead. A '#' that does
// not start a header is not a frame start. An empty payload is a valid frame; a tag outside [A-Z][A-Z0-9]*, an
// empty tag and a header without its ':' are not headers.
//
// Two readers disagree on where a payload stops, so the end rule is an explicit argument and each call site names
// the rule it has always used:
//   End::any_hash    the payload stops at the next '#' of any kind; a payload never contains '#' and text after a
//                    stray '#' up to the next header is dropped. The bridge, the flight recorder and the relay
//                    filter read it this way.
//   End::next_header the payload stops at the next header; a '#' that starts no header stays in the payload. The
//                    lane splitter, the receive assembler, the NN/NL extractor and the budget filter read it this way.
// The two rules give identical frames on every string whose payloads hold no '#'. The payload encoders reserve '#',
// but every producer builds its own payload and nothing on the wire enforces it, so a site keeps the rule it already
// had: moving a site to the other rule changes what it accepts from a peer.
#include <cstddef>
#include <iterator>
#include <string_view>

namespace nola::x1
{
enum class End
{
    any_hash,
    next_header,
};

[[nodiscard]] constexpr bool tag_first(char c) noexcept
{
    return c >= 'A' && c <= 'Z';
}
[[nodiscard]] constexpr bool tag_char(char c) noexcept
{
    return tag_first(c) || (c >= '0' && c <= '9');
}

// Index of the ':' that closes the header starting at s[at], or npos when no header starts there.
[[nodiscard]] inline size_t header_colon(std::string_view s, size_t at) noexcept
{
    if (at >= s.size() || s[at] != '#')
        return std::string_view::npos;
    size_t j = at + 1;
    if (j >= s.size() || !tag_first(s[j]))
        return std::string_view::npos;
    while (j < s.size() && tag_char(s[j]))
        ++j;
    return j < s.size() && s[j] == ':' ? j : std::string_view::npos;
}

// First header at or after `from`: its '#' index, with `colon` set to its ':' index; npos when there is none.
[[nodiscard]] inline size_t find_header(std::string_view s, size_t from, size_t &colon) noexcept
{
    for (size_t h = s.find('#', from); h != std::string_view::npos; h = s.find('#', h + 1))
    {
        colon = header_colon(s, h);
        if (colon != std::string_view::npos)
            return h;
    }
    return std::string_view::npos;
}

// Where the payload that starts at `from` stops under `end`.
[[nodiscard]] inline size_t payload_end(std::string_view s, size_t from, End end) noexcept
{
    size_t stop;
    if (end == End::any_hash)
        stop = s.find('#', from);
    else
    {
        size_t colon = 0;
        stop = find_header(s, from, colon);
    }
    return stop == std::string_view::npos ? s.size() : stop;
}

// One frame: [begin, end) covers the header and the payload, so concatenating frames reproduces the input minus the
// lead (and, under End::any_hash, minus the text a stray '#' cut off).
struct Frame
{
    std::string_view tag;
    std::string_view payload;
    size_t begin = 0;
    size_t end = 0;
};

[[nodiscard]] inline Frame frame_at(std::string_view s, size_t begin, size_t colon, End end) noexcept
{
    const size_t stop = payload_end(s, colon + 1, end);
    return {s.substr(begin + 1, colon - begin - 1), s.substr(colon + 1, stop - colon - 1), begin, stop};
}

// Reads the first frame at or after `pos` and moves `pos` to its end; false when no header is left.
[[nodiscard]] inline bool next_frame(std::string_view s, size_t &pos, End end, Frame &out) noexcept
{
    size_t colon = 0;
    const size_t h = find_header(s, pos, colon);
    if (h == std::string_view::npos)
    {
        pos = s.size();
        return false;
    }
    out = frame_at(s, h, colon, end);
    pos = out.end;
    return true;
}

// Range over the frames of `s`, in order.
class Frames
{
  public:
    class Iterator
    {
      public:
        Iterator(std::string_view s, size_t pos, End end) noexcept : s_(s), pos_(pos), end_(end)
        {
            advance();
        }
        [[nodiscard]] const Frame &operator*() const noexcept
        {
            return cur_;
        }
        [[nodiscard]] const Frame *operator->() const noexcept
        {
            return &cur_;
        }
        Iterator &operator++() noexcept
        {
            advance();
            return *this;
        }
        [[nodiscard]] bool operator==(std::default_sentinel_t) const noexcept
        {
            return done_;
        }

      private:
        void advance() noexcept
        {
            done_ = !next_frame(s_, pos_, end_, cur_);
        }
        std::string_view s_;
        size_t pos_;
        End end_;
        Frame cur_;
        bool done_ = false;
    };

    Frames(std::string_view s, End end, size_t from = 0) noexcept : s_(s), end_(end), from_(from)
    {
    }
    [[nodiscard]] Iterator begin() const noexcept
    {
        return Iterator(s_, from_, end_);
    }
    [[nodiscard]] std::default_sentinel_t end() const noexcept
    {
        return {};
    }

  private:
    std::string_view s_;
    End end_;
    size_t from_;
};

[[nodiscard]] inline Frames frames(std::string_view s, End end, size_t from = 0) noexcept
{
    return Frames(s, end, from);
}

// First frame at or after `from` whose header reads exactly "#<tag>:". The tag is compared literally, so a tag outside
// [A-Z][A-Z0-9]* (an internal pseudo tag) still matches.
[[nodiscard]] inline bool find_frame(std::string_view s, std::string_view tag, End end, Frame &out,
                                     size_t from = 0) noexcept
{
    for (size_t h = s.find('#', from); h != std::string_view::npos; h = s.find('#', h + 1))
    {
        const size_t colon = h + 1 + tag.size();
        if (colon < s.size() && s[colon] == ':' && s.compare(h + 1, tag.size(), tag) == 0)
        {
            out = frame_at(s, h, colon, end);
            return true;
        }
    }
    return false;
}

// Payload of the first frame whose header reads "#<tag>:" (compared literally, as in find_frame); empty when there is
// none.
[[nodiscard]] inline std::string_view payload_of(std::string_view s, std::string_view tag, End end) noexcept
{
    Frame f;
    return find_frame(s, tag, end, f) ? f.payload : std::string_view();
}

// Where the lead (the text before the first frame) stops: at the first '#' under End::any_hash, at the first header
// under End::next_header. The whole string when there is none.
[[nodiscard]] inline size_t lead_end(std::string_view s, End end) noexcept
{
    return payload_end(s, 0, end);
}

[[nodiscard]] inline std::string_view lead(std::string_view s, End end) noexcept
{
    return s.substr(0, lead_end(s, end));
}
} // namespace nola::x1
