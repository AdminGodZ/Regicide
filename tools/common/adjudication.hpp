#pragma once

#include <algorithm>
#include <string>

#include "egdb/egdb.hpp"

namespace cbt {

// Referee policy for the standard 79-ply clock. Probe only after testing
// for an immobile player and for actual draws under the game rules.
struct GameTables {
    int wld = 0;
    int mtc = 0;

    bool load(const std::string& directory) {
        if (!regicide::egdb::init(directory, 0)) return false;
        wld = regicide::egdb::max_pieces();
        mtc = std::min({6, wld, regicide::egdb::max_mtc_pieces()});
        return wld >= 2;
    }

    regicide::egdb::Wld probe(regicide::Bitboard black, regicide::Bitboard white, regicide::Bitboard kings,
                              regicide::Color side, int reversible) const {
        using namespace regicide::egdb;
        const int count = regicide::popcount(black | white);
        if (count > wld) return Wld::Unknown;
        // Either player can still hold a table draw with a shorter clock.
        // A decisive result needs a fresh reversible window and the clock
        // corrections through six pieces. Play on in all other cases.
        const Wld result = probe_for_play(black, white, kings, side);
        if (result == Wld::Draw || result == Wld::Unknown) return result;
        if (reversible || count > mtc) return Wld::Unknown;
        const int d = conversion_bound(black, white, kings, side);
        return d >= 0 && d < MATCH_DRAW_PLIES ? result : Wld::Unknown;
    }
};

}  // namespace cbt
