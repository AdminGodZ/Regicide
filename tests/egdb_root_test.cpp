// A root the endgame database decides is played from the database, past the book and the avoid list: a book move
// that throws the win is not taken, and the avoid list does not push the engine off the move it would choose.
// The same for a root the database knows as a draw: neither a book move nor the avoid list makes it a loss.
// Builds a 2..3-piece database in a temporary directory and checks both WLD-only and distance play.
#include <algorithm>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "book.hpp"
#include "egdb/egdb.hpp"
#include "movegen.hpp"
#include "position.hpp"
#include "search.hpp"
#include "test_egdb.hpp"

using namespace regicide;
using egdb::Wld;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

Wld probe(const Position& p) { return egdb::probe(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move()); }

}  // namespace

int main() {
    const std::string dir = test_egdb::build("egdb-root-test", 3);
    check(!dir.empty(), "build and load 2..3 pieces");

    // Black wins; some moves keep the win, at least one throws it.
    Position p;
    check(p.set_fen("B:WK1:BK6,K10"), "set_fen");
    check(probe(p) == Wld::Win, "the root is a database win");
    MoveList moves;
    generate_moves(p, moves);
    std::vector<Move> keep, the_rest;
    for (const Move& m : moves) {
        Position q = p;
        q.make_move(m);
        (probe(q) == Wld::Loss ? keep : the_rest).push_back(m);
    }
    check(keep.size() > 1 && !the_rest.empty(), "several moves keep the win and one does not");

    if (failures == 0) {
        Engine e;
        e.set_hash_mb(1);
        e.set_evaluator(Evaluator::hce());
        e.set_egdb_pieces(3);
        e.set_egdb_mtc_pieces(0);
        Limits l;
        l.depth = 2;

        auto book = std::make_shared<Book>();
        book->add(Book::make_entry(p, the_rest[0], 100, 12));
        book->finalize();
        e.set_book(book);
        e.set_position(p);
        const SearchResult r = e.go(l);
        Position q = p;
        q.make_move(r.best);
        check(probe(q) == Wld::Loss && r.nodes > 0, "a database win is searched, not thrown by the book move");

        e.set_book(nullptr);
        e.new_game();
        e.set_position(p);
        const Move chosen = e.go(l).best;
        auto avoid = std::make_shared<Book>();
        avoid->add_avoid(Book::make_entry(p, chosen, 0, 1));
        avoid->finalize();
        e.set_avoid(avoid);
        e.new_game();
        e.set_position(p);
        check(e.go(l).best == chosen, "a database-decided root ignores the avoid list");
    }

    // A drawn root with a move that loses at once (10-14 is captured, and Black has no piece left).
    Position d;
    check(d.set_fen("B:WK18:BK10"), "set_fen");
    check(probe(d) == Wld::Draw, "the second root is a database draw");
    std::vector<Move> drawing, losing;
    moves.clear();
    generate_moves(d, moves);
    for (const Move& m : moves) {
        Position q = d;
        q.make_move(m);
        (probe(q) == Wld::Draw ? drawing : losing).push_back(m);
    }
    check(!drawing.empty() && !losing.empty(), "some moves keep the draw and one does not");
    if (failures == 0) {
        Engine e;
        e.set_hash_mb(1);
        e.set_evaluator(Evaluator::hce());
        e.set_egdb_pieces(3);
        e.set_egdb_mtc_pieces(0);
        Limits l;
        l.depth = 5;
        auto keeps = [&](const char* what) {
            e.new_game();
            e.set_position(d);
            Position q = d;
            q.make_move(e.go(l).best);
            check(probe(q) == Wld::Draw, what);
        };

        auto book = std::make_shared<Book>();
        book->add(Book::make_entry(d, losing[0], 0, 20));
        book->finalize();
        e.set_book(book);
        keeps("a database draw is not lost by a book move");

        e.set_book(nullptr);
        auto avoid = std::make_shared<Book>();
        for (const Move& m : drawing) avoid->add_avoid(Book::make_entry(d, m, 0, 20));
        avoid->finalize();
        e.set_avoid(avoid);
        keeps("a database draw is not lost by an avoid list that names every drawing move");
    }

    // On drawn boards with no history, the first choice should maximise
    // the share of replies which turn the draw into a win for us.
    {
        Engine e;
        e.set_egdb_pieces(3);
        Limits l;
        l.depth = 1;
        int improved = 0;
        for (int b = 0; b < 32; ++b)
            for (int w = 0; w < 32; ++w) {
                if (b == w) continue;
                Position q;
                q.set(bit(b), bit(w), bit(b) | bit(w), BLACK);
                if (probe(q) != Wld::Draw) continue;
                auto fraction = [&](const Move& m) {
                    Position child = q;
                    child.make_move(m);
                    if (probe(child) != Wld::Draw) return -1.0;
                    MoveList replies;
                    generate_moves(child, replies);
                    int wins = 0;
                    for (const auto& r : replies) {
                        Position after = child;
                        after.make_move(r);
                        wins += probe(after) == Wld::Win;
                    }
                    return double(wins) / double(replies.size());
                };
                MoveList legal;
                generate_moves(q, legal);
                double best = 0;
                for (const Move& m : legal) best = std::max(best, fraction(m));
                e.set_position(q);
                e.params.draw_pressure = 0;
                const double old = fraction(e.go(l).best);
                e.params.draw_pressure = 1;
                const auto r = e.go(l);
                check(fraction(r.best) == best && r.score == 0 && e.claim(r) == Engine::Claim::None,
                      "hold the draw and leave the narrowest defence at " + q.fen());
                improved += best > old;
            }
        check(improved > 0, "table pressure changes a drawn choice");
    }

    // The tables know the board, not the game: in a lost ending the move that repeats a position for the third
    // time draws at once and is played instead of the longest defence. Every Black move before it is the engine's
    // own table move.
    {
        Position g;
        check(g.set_fen("B:WK21,K25:BK4"), "set_fen");
        std::vector<Position> history;
        bool legal = true;
        for (const char* text : {"4-8", "25-30", "8-11", "21-17", "11-15", "17-13", "15-19", "13-17", "19-15", "17-21",
                                 "15-10", "21-17"}) {
            Move m;
            legal = legal && parse_move(g, text, m);
            history.push_back(g);
            g.make_move(m);
        }
        check(legal && g.fen() == "B:WK17,K30:BK10" && probe(g) == Wld::Loss, "the lost position is reached");
        Move repeat;
        check(parse_move(g, "10-15", repeat), "10-15 is legal");
        Engine e;
        e.set_hash_mb(1);
        e.set_evaluator(Evaluator::hce());
        e.set_egdb_pieces(3);
        e.set_egdb_mtc_pieces(3);
        e.set_position(g, history);
        Limits l;
        l.depth = 4;
        const SearchResult r = e.go(l);
        check(r.best == repeat && r.score == SCORE_DRAW, "a lost root takes the draw by a third occurrence");
        // The draw is a fact about the game, so it holds for a restricted move list too, and another move given
        // alone keeps the table's loss.
        Move other;
        check(parse_move(g, "10-6", other), "10-6 is legal");
        l.searchmoves = {repeat};
        const SearchResult only_repeat = e.go(l);
        check(only_repeat.best == repeat && only_repeat.score == SCORE_DRAW,
              "searchmoves 10-15: the third occurrence is a draw");
        l.searchmoves = {other};
        const SearchResult only_other = e.go(l);
        check(only_other.best == other && only_other.score < -SCORE_KNOWN_WIN, "searchmoves 10-6: the table's loss");
        l.searchmoves.clear();
        e.new_game();
        e.set_position(g);  // the same board without its history: the table move
        check(e.go(l).best != repeat, "without the history the longest defence is played");
    }

    // Each normal table move permits White to return to the starting board for the third time.
    // In the first two cases the alternative has the same distance. In the third it costs one more ply.
    struct Case {
        const char* start;
        const char* moves[6];
        const char *usual, *safe;
        int distance;
    };
    const Case cases[] = {
        {"B:WK8:BK2,K5", {"5-1", "8-3", "1-5", "3-8", "5-1", "8-3"}, "1-5", "1-6", 6},
        {"B:WK16:BK3,K7", {"7-10", "16-12", "10-7", "12-16", "7-10", "16-12"}, "10-7", "10-15", 3},
        {"B:WK11:BK12,K23", {"23-19", "11-16", "19-23", "16-11", "23-19", "11-16"}, "19-23", "19-24", 4},
    };
    for (const Case& t : cases) {
        Position g;
        check(g.set_fen(t.start), "history start");
        std::vector<Position> history;
        for (const char* text : t.moves) {
            Move m;
            if (!parse_move(g, text, m)) {
                check(false, "legal history");
                break;
            }
            history.push_back(g);
            g.make_move(m);
        }
        check(probe(g) == Wld::Win, "reach the won board");
        Engine e;
        e.set_hash_mb(1);
        e.set_evaluator(Evaluator::hce());
        e.set_egdb_pieces(3);
        Limits l;
        l.depth = 4;
        e.set_position(g);
        const Move usual = e.go(l).best;
        check(move_text(g, usual) == t.usual, "the ordinary table move without history at " + g.fen());

        auto keeps_win = [&](const Move& m) {
            Position c = g;
            c.make_move(m);
            if (probe(c) != Wld::Loss || std::count(history.begin(), history.end(), c) >= 2) return false;
            MoveList replies;
            generate_moves(c, replies);
            for (const Move& reply : replies) {
                Position after = c;
                after.make_move(reply);
                if (std::count(history.begin(), history.end(), after) + (after == g) >= 2) return false;
            }
            return true;
        };
        check(!keeps_win(usual), "the ordinary move gives White a draw");
        e.set_position(g, history);
        l.searchmoves = {usual};
        SearchResult forced = e.go(l);
        check(forced.best == usual && forced.score == SCORE_DRAW && e.claim(forced) == Engine::Claim::None,
              "the opponent can draw but has yet to do so");
        forced.score = SCORE_DB_WIN;
        check(e.claim(forced) == Engine::Claim::None, "the claim independently checks a scoring move");
        l.searchmoves.clear();
        const SearchResult alt = e.go(l);
        check(move_text(g, alt.best) == t.safe && keeps_win(alt.best) && alt.nodes == 0,
              "choose a different table win before White can repeat at " + g.fen());
        check(alt.score == SCORE_DB_WIN - t.distance && e.claim(alt) == Engine::Claim::Win,
              "the alternative is scored at its own distance at " + g.fen());
        e.set_egdb_mtc_pieces(0);
        e.set_stop_poll([] { return true; });
        check(keeps_win(e.go(l).best), "play-now in WLD-only search avoids the drawing reply");
        e.set_stop_poll({});
        check(keeps_win(e.go(l).best), "WLD-only search avoids the drawing reply");
    }

    // Checking only the first reply failed these legal histories. The defender can force a draw
    // several plies into the normal table line. These alternatives were verified by retrograde
    // analysis with the boards already seen twice removed from the game graph.
    struct Trap {
        const char *start, *moves, *trap, *winning, *other;
    };
    const Trap traps[] = {
        {"B:WK12:BK8,K24", "8-4 12-16 4-8 16-12 8-4 12-16", "24-20", "24-27", "24-28"},
        {"B:WK12:BK15", "15-18 12-8 18-15 8-12 15-18 12-8", "18-14", "18-23", ""},
        {"B:WK21:BK1,K9", "1-5 21-17 5-1 17-21 1-5 21-17 9-6 17-14 6-1 14-17 1-6 17-14", "6-1", "5-1", "6-2"},
    };
    for (const auto& t : traps) {
        Position g;
        check(g.set_fen(t.start), "trap start");
        std::vector<Position> history;
        std::istringstream line(t.moves);
        for (std::string text; line >> text;) {
            Move m;
            if (!parse_move(g, text, m)) {
                check(false, "illegal trap history");
                break;
            }
            history.push_back(g);
            g.make_move(m);
        }
        Engine e;
        e.set_hash_mb(1);
        e.set_egdb_pieces(3);
        e.set_position(g, history);
        Limits l;
        l.depth = 4;
        const SearchResult r = e.go(l);
        const std::string best = move_text(g, r.best);
        check((best == t.winning || best == t.other) && e.claim(r) == Engine::Claim::Win,
              "find the forced win at " + g.fen() + ", chose " + best + " score " + std::to_string(r.score));
        Move trap;
        check(parse_move(g, t.trap, trap), "trap move is legal");
        l.searchmoves = {trap};
        const SearchResult only = e.go(l);
        check(only.best == trap && only.score < SCORE_KNOWN_WIN && e.claim(only) == Engine::Claim::None,
              "no win claim on a line refuted by a later repetition at " + g.fen());
        bool polled = false;
        e.set_stop_poll([&] { return polled = true; });
        const SearchResult stopped = e.go(l);
        check(polled && stopped.best == trap && stopped.score < SCORE_KNOWN_WIN &&
                  e.claim(stopped) == Engine::Claim::None,
              "an interrupted proof cannot certify the fallback at " + g.fen());
    }

    test_egdb::remove(dir);
    return failures == 0 ? 0 : 1;
}
