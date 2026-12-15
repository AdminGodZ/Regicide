// Verifies move generation against known perft counts for English checkers.
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <random>

#include "movegen.hpp"
#include "perft.hpp"
#include "position.hpp"

using namespace regicide;

// Direct board walk independent of the jump masks. Preserve direction and piece
// order too, since the search uses generation order to break ties.
static void jumps(const Position& pos, MoveList& moves, int from, int sq, Bitboard taken) {
    const Color us = pos.side_to_move();
    const bool king = pos.kings() & bit(from);
    bool extended = false;
    if (king || !(bit(sq) & promo_row(us))) {
        for (int d = dir_begin(us, king); d < dir_end(us, king); ++d) {
            const int over = NEIGHBOR[sq][d];
            if (over < 0 || !(pos.pieces(~us) & ~taken & bit(over))) continue;
            const int to = NEIGHBOR[over][d];
            if (to < 0 || (to != from && (bit(to) & pos.occupied()))) continue;
            extended = true;
            jumps(pos, moves, from, to, taken | bit(over));
        }
    }
    if (taken && !extended) {
        Move m{std::uint8_t(from), std::uint8_t(sq), taken};
        if (std::find(moves.begin(), moves.end(), m) == moves.end()) moves.push(m);
    }
}

static bool compare(const Position& pos) {
    const Color us = pos.side_to_move();
    const auto targets = quiet_moves(pos, us);
    MoveList steps;
    targets.append(steps);
    std::size_t index = 0;
    Bitboard all = 0;
    for (int d = 0; d < 4; ++d)
        for (int to = 0; to < 32; ++to) {
            const int from = NEIGHBOR[to][opposite(d)];
            if (from < 0 || !(pos.pieces(us) & bit(from)) || pos.occupied() & bit(to)) continue;
            const bool king = pos.kings() & bit(from);
            if (d < dir_begin(us, king) || d >= dir_end(us, king)) continue;
            if (index >= steps.size() || steps[index] != Move{std::uint8_t(from), std::uint8_t(to), 0}) return false;
            all |= bit(to);
            ++index;
        }
    if (index != steps.size() || targets.squares() != all || quiet_move_count(pos, us) != int(index)) return false;
    MoveList actual, expected;
    generate_captures(pos, actual);
    Bitboard starts = 0;
    for (Bitboard pieces = pos.pieces(pos.side_to_move()); pieces;) {
        const int from = pop_lsb(pieces);
        jumps(pos, expected, from, from, 0);
    }
    for (const Move& m : expected) starts |= bit(m.from);
    if (starts == capturers(pos, pos.side_to_move()) &&
        std::equal(actual.begin(), actual.end(), expected.begin(), expected.end()))
        return true;
    std::cerr << "FAIL captures at " << pos.fen() << '\n';
    return false;
}

int main() {
    constexpr std::uint64_t expected[] = {1, 7, 49, 302, 1469, 7361, 36768, 179740, 845931, 3963680, 18391564};

    Position pos;
    int failures = 0;
    for (int depth = 0; depth < static_cast<int>(std::size(expected)); ++depth) {
        std::uint64_t got = perft(pos, depth);
        bool ok = got == expected[depth];
        std::cout << (ok ? "ok   " : "FAIL ") << "perft(" << depth << ") = " << got;
        if (!ok) std::cout << " (expected " << expected[depth] << ")";
        std::cout << '\n';
        failures += !ok;
    }
    // Every placement of a single jumper and target, then mixed multi-jump positions.
    std::mt19937 rng(0xabba);
    for (Color us : {BLACK, WHITE}) {
        for (int sq = 0; sq < 32; ++sq) {
            for (int over = 0; over < 32; ++over) {
                if (sq == over) continue;
                pos.set(us == BLACK ? bit(sq) : bit(over), us == WHITE ? bit(sq) : bit(over), 0, us);
                if (!compare(pos)) return 1;
            }
        }
        for (int i = 0; i < 50000; ++i) {
            const Bitboard occupied = rng();
            const Bitboard black = occupied & rng(), white = occupied & ~black;
            if (popcount(black) > 12 || popcount(white) > 12) continue;
            const Bitboard kings = (black & ROW_0) | (white & ROW_7) | ((i & 1) ? (occupied & rng()) : 0);
            pos.set(black, white, kings, us);
            if (!compare(pos)) return 1;
        }
    }
    return failures == 0 ? 0 : 1;
}
