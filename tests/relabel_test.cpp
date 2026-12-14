// The first database result is a target for earlier training positions. A later blunder can change the result.
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

#include "relabel.hpp"
#include "test_egdb.hpp"

using namespace regicide;

namespace {

DataRecord record(const char* fen, int result) {
    Position p;
    if (!p.set_fen(fen)) std::abort();
    DataRecord r = DataRecord::make(p, -37);
    r.result = std::int8_t(result);
    return r;
}

bool check(std::vector<DataRecord> game, const std::vector<int>& results) {
    auto expected = game;
    std::size_t changes = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        changes += expected[i].result != results.at(i);
        expected[i].result = std::int8_t(results[i]);
    }
    const auto count = truth::relabel_game(game, 3);
    if (count != changes || std::memcmp(game.data(), expected.data(), game.size() * sizeof(DataRecord)) != 0)
        return false;
    return truth::relabel_game(game, 3) == 0;
}

}  // namespace

int main() {
    const auto dir = test_egdb::build("truth-relabel", 3);
    if (dir.empty()) return 1;
    auto prefix = record("W:WK13,K30:BK14,K22", -1);
    prefix.stm |= DataRecord::GAME_START;
    auto win = record("B:WK13:BK14,K22", -1);
    win.stm |= DataRecord::PROVEN;
    win.score = DataRecord::PROVEN_SCORE;
    // Black plays 22-17, giving away a king to 13x22. Both positions after the mistake are drawn.
    const auto reply = record("W:WK13:BK14,K17", -1);
    const auto draw = record("B:WK22:BK14", -1);
    const bool ok = check({prefix, win, reply, draw}, {1, 1, 0, 0}) &&
                    check({record("B:WK13:BK14,K22", 1), record("B:WK22:BK14", 1)}, {1, 0}) &&
                    check({prefix, record("W:W10:B6", 0)}, {-1, -1}) &&
                    check({record("W:WK3:BK1,K2", 0)}, {1}) && check({prefix}, {-1});
    test_egdb::remove(dir);
    if (!ok) std::cerr << "incorrect training result, count or record metadata after relabelling\n";
    return ok ? 0 : 1;
}
