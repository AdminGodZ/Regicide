#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "position.hpp"

namespace regicide {

class MoveList {
public:
    static constexpr std::size_t CAPACITY = 128;

    void push(const Move& m) { moves_.m[size_++] = m; }
    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    void clear() { size_ = 0; }
    const Move& operator[](std::size_t i) const { return moves_.m[i]; }
    Move& operator[](std::size_t i) { return moves_.m[i]; }
    const Move* begin() const { return moves_.m; }
    const Move* end() const { return moves_.m + size_; }
    Move* begin() { return moves_.m; }
    Move* end() { return moves_.m + size_; }

private:
    // Left uninitialised: a list is built at every search node, and zeroing 128 moves cost more than the
    // move generation itself.
    union Storage {
        Storage() {}
        Move m[CAPACITY];
    } moves_;
    std::size_t size_ = 0;
};

// Pieces of colour c that can move one step in direction d.
inline Bitboard movers(const Position& pos, Color c, int d) {
    const bool men_dir = c == WHITE ? d < 2 : d >= 2;
    return men_dir ? pos.pieces(c) : pos.kings(c);
}

namespace detail {

// A jump spans two rows. Unlike a single step its index offset is the same on both
// row parities. Exclude the first or last playable square of each row to prevent wrap.
struct Jumps {
    Bitboard left, right;
    Bitboard starts() const { return left | right; }
};

inline Jumps jumps(Bitboard opp, Bitboard empty, Color forward) {
    constexpr Bitboard left = 0x11111111u, right = 0x88888888u;
    if (forward == WHITE)
        return {down_right(opp) & (empty >> 7) & ~left, down_left(opp) & (empty >> 9) & ~right};
    return {up_right(opp) & (empty << 9) & ~left, up_left(opp) & (empty << 7) & ~right};
}

inline Bitboard capturers(const Position& pos, Color c, Jumps forward) {
    Bitboard r = forward.starts() & pos.pieces(c);
    if (const Bitboard kings = pos.kings(c)) r |= jumps(pos.pieces(~c), pos.empty(), ~c).starts() & kings;
    return r;
}

}  // namespace detail

// Pieces of colour c that have at least one capture available.
inline Bitboard capturers(const Position& pos, Color c) {
    return detail::capturers(pos, c, detail::jumps(pos.pieces(~c), pos.empty(), c));
}

inline bool has_capture(const Position& pos, Color c) { return capturers(pos, c) != 0; }

// Test mobility before shallow pruning, then enumerate the same destinations
// only for surviving nodes. A target can be reached from multiple directions.
struct QuietTargets {
    Bitboard by_dir[4];

    Bitboard squares() const { return by_dir[0] | by_dir[1] | by_dir[2] | by_dir[3]; }
    void append(MoveList& list) const;
};

inline QuietTargets quiet_moves(const Position& pos, Color c) {
    QuietTargets r;
    for (int d = 0; d < 4; ++d) r.by_dir[d] = shift(movers(pos, c, d), d) & pos.empty();
    return r;
}

// Destination squares of non-capturing moves for colour c (ignores compulsory capture).
inline Bitboard quiet_targets(const Position& pos, Color c) { return quiet_moves(pos, c).squares(); }

// Number of non-capturing moves for colour c.
inline int quiet_move_count(const Position& pos, Color c) {
    int n = 0;
    const auto moves = quiet_moves(pos, c);
    for (Bitboard targets : moves.by_dir) n += popcount(targets);
    return n;
}

// Legal moves only. Captures are compulsory; if any exist, only captures are returned.
// Multi-jumps are generated as a single move; identical (from, to, captures) results are deduplicated.
void generate_moves(const Position& pos, MoveList& list);

// Appends all captures (possibly none) for the side to move.
void generate_captures(const Position& pos, MoveList& list);

// Parses PDN move text ("11-15", "22x15", "9x18x27") into a legal move. Intermediate squares of a capture path
// disambiguate king captures that share origin and destination. Returns false if no legal move matches.
bool parse_move(const Position& pos, const std::string& text, Move& out);

// Squares visited by a move: origin, every landing square of a multi-jump, destination.
std::vector<int> move_path(const Position& pos, const Move& m);

// PDN text of a legal move of `pos`, a capture with every square it lands on ("9x18x27"): unlike move_to_string,
// which gives the two end squares only, parse_move reads it back as the same move.
std::string move_text(const Position& pos, const Move& m);

}  // namespace regicide
