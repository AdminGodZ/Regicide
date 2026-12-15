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
             Case{"B:WK11,K13,K17:B4,21,23", 1, 79, "21-25"},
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
    if (data) {
        // A clock-safe route still has to avoid boards seen twice earlier in this game.
        // 6-2 15-11 2-6 11-15 allows a draw. The 6-9 route wins within 48 quiet plies.
        Position p;
        check(p.set_fen("B:W5,K18,29:B1,K6,K8"), "set pressure position");
        std::vector<Position> history;
        for (const char* text : {"8-4", "18-15", "4-8", "15-18", "8-4", "18-15"}) {
            Move m;
            if (!parse_move(p, text, m)) return 1;
            history.push_back(p);
            p.make_move(m);
        }
        e.set_position(p, history);
        Limits l;
        l.depth = 3;
        const auto r = e.go(l);
        check(move_text(p, r.best) == "6-9" && r.score == SCORE_DB_WIN - 48 && e.claim(r) == Engine::Claim::Win,
              "force progress at " + p.fen());
        e.set_stop_poll([] { return true; });
        const auto stopped = e.go(l);
        check(move_text(p, stopped.best) != "6-2" && e.claim(stopped) == Engine::Claim::None,
              "immediate stop avoids the four-ply trap without claiming");
        e.set_egdb_mtc_pieces(0);
        const auto wld = e.go(l);
        check(move_text(p, wld.best) != "6-2" && e.claim(wld) == Engine::Claim::None,
              "WLD-only fallback avoids the same trap");
        e.set_stop_poll({});
        e.set_egdb_mtc_pieces(6);
        Move trap;
        if (!parse_move(p, "6-2", trap)) return 1;
        l.searchmoves = {trap};
        const auto failed = e.go(l);
        check(failed.score == SCORE_DRAW && e.claim(failed) == Engine::Claim::None, "detect four-ply defence");
        // Make the mistake and give the engine the other side. The draw is
        // available, but only after the third occurrence two moves later.
        history.push_back(p);
        p.make_move(trap);
        e.set_position(p, history);
        l.searchmoves.clear();
        const auto defence = e.go(l);
        check(move_text(p, defence.best) == "15-11" && defence.score == SCORE_DRAW &&
                  e.claim(defence) == Engine::Claim::None, "play the saving defence without a premature draw claim");
        e.set_stop_poll([] { return true; });
        const auto quick = e.go(l);
        check(move_text(p, quick.best) == "15-11" && e.claim(quick) == Engine::Claim::None,
              "keep the verified short defence on play-now");
    } else {
        std::cout << "Checked embedded corrections only. Six-piece files unavailable.\n";
    }
    return errors != 0;
}
