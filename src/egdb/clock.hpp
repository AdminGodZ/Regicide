#pragma once

#include "egdb/board.hpp"

namespace regicide::egdb::detail {

// -1 leaves MTC unchanged, 0..78 is a clock-safe bound and 79 is a draw.
int clock_correction(Bitboard black, Bitboard white, Bitboard kings, Color stm);

// Unique for a canonical three-against-three board. Each of the six digits holds
// a square and a king flag, ordered by side and then increasing square index.
constexpr std::uint64_t six_key(const Pos& p) {
    std::uint64_t key = 0;
    const Bitboard kings = p.sk | p.ok;
    for (Bitboard side : {p.sm | p.sk, p.om | p.ok})
        while (side) {
            const int sq = pop_lsb(side);
            key = (key << 6) | (sq + ((kings & bit(sq)) ? 32 : 0));
        }
    return key;
}

}  // namespace regicide::egdb::detail
