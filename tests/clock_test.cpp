// The board-only table can see a win in two quiet plies, yet the forced
// promotion leads to another six-piece ending needing 81 more quiet plies.
#include <cstdlib>
#include <iostream>
#include <string>

#include "egdb/clock.hpp"
#include "egdb/egdb.hpp"
#include "movegen.hpp"
#include "search.hpp"

using namespace regicide;

int main() {
    int errors = 0;
    auto check = [&](bool ok, const std::string& why) {
        if (!ok) {
            std::cerr << "FAIL " << why << '\n';
            ++errors;
        }
    };
    const char* env = std::getenv("REGICIDE_EGDB");
    const char* home = std::getenv("HOME");
    const auto dir = env ? env : std::string(home ? home : ".") + "/regicide-data/egdb";
    const bool data = egdb::init(dir, 0) && egdb::max_pieces() >= 6 && egdb::max_mtc_pieces() >= 6;
    Engine e;
    e.set_egdb_pieces(data ? 6 : 0);
    struct Case {
        const char* fen;
        int original, bound;
        const char* move;
    };
    for (const auto& t : {
             Case{"B:WK3,6,29:BK7,K22,K28", 2, 79, ""},
             Case{"W:WK3,6,29:BK2,K22,K28", 1, 79, "6-1"},
             Case{"B:WK1,K3,29:BK2,K22,K28", 81, 79, ""},
             Case{"B:W5,K7,29:BK6,K17,K20", -1, -1, ""},
             Case{"B:W5,15,29:BK2,K24,27", 0, 1, "2-7"},
             Case{"B:WK3,10,29:BK2,K22,K28", 2, 4, ""},
         }) {
        Position p;
        check(p.set_fen(t.fen), t.fen);
        for (int i = 0; i < 2; ++i) {
            const auto b = p.pieces(BLACK), w = p.pieces(WHITE), k = p.kings();
            const auto side = p.side_to_move();
            const int bound = egdb::detail::clock_correction(b, w, k, side);
            check(bound == t.bound, p.fen() + " bound " + std::to_string(bound));
            if (data && t.original >= 0) {
                check(egdb::probe_mtc(b, w, k, side) == t.original, "raw MTC " + p.fen());
                const bool draw = t.bound == NO_PROGRESS_PLIES;
                check(egdb::conversion_bound(b, w, k, side) == (draw ? egdb::MTC_DRAW : t.bound), p.fen());
                check((egdb::probe_for_play(b, w, k, side) == egdb::Wld::Draw) == draw, "match WLD " + p.fen());
                e.set_position(p);
                Limits limits;
                limits.depth = 3;
                auto result = e.go(limits);
                check(!result.nodes && result.score == (draw ? SCORE_DRAW : SCORE_DB_WIN - t.bound), "score " + p.fen());
                check(e.claim(result) == (draw ? Engine::Claim::None : Engine::Claim::Win), "claim " + p.fen());
                if (!i && *t.move) check(move_text(p, result.best) == t.move, "move " + p.fen());
            }
            using egdb::detail::rev;
            p.set(rev(w), rev(b), rev(k), ~side);
        }
    }
    if (!data) std::cout << "Checked embedded corrections only. Six-piece files unavailable.\n";
    return errors != 0;
}
