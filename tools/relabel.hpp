#pragma once

#include <cstdint>
#include <span>

#include "datafile.hpp"
#include "egdb/egdb.hpp"

namespace regicide::truth {

// Training results are always relative to Black, while the database answers for the side to move.
inline int db_black(const DataRecord& r) {
    const egdb::Wld w = egdb::probe(r.black, r.white, r.kings, r.color());
    if (w == egdb::Wld::Unknown) return 2;
    const int s = w == egdb::Wld::Win ? 1 : w == egdb::Wld::Loss ? -1 : 0;
    return r.color() == BLACK ? s : -s;
}

// Back up the first known result to the prefix. After that, a mistake can change the value at any ply.
// Carry the last known result across gaps, and leave games entirely outside the tables alone.
inline std::size_t relabel_game(std::span<DataRecord> game, int db) {
    std::size_t changed = 0;
    int value = 2;
    auto assign = [&](DataRecord& r) {
        changed += r.result != value;
        r.result = std::int8_t(value);
    };
    for (std::size_t i = 0; i < game.size(); ++i) {
        DataRecord& r = game[i];
        const int own = r.pieces() <= db ? db_black(r) : 2;
        if (value == 2) {
            if (own == 2) continue;
            value = own;
            for (DataRecord& earlier : game.first(i)) assign(earlier);
        } else if (own != 2) {
            value = own;
        }
        assign(r);
    }
    return changed;
}

}  // namespace regicide::truth
