// Loads the CheckerBoard engine library and plays a self-play game through getmove(), checking that every
// returned board is reachable from the previous one by exactly one legal move.
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>

#include "book.hpp"
#include "movegen.hpp"
#include "position.hpp"
#include "test_egdb.hpp"

using namespace regicide;

namespace {

using Board8x8 = int[8][8];
using GetMove = int (*)(Board8x8, int, double, char*, int*, int, int, void*);
using EngineCommand = int (*)(const char*, char*);

void to_board(const Position& p, Board8x8 b) {
    std::memset(b, 0, sizeof(Board8x8));
    for (int sq = 0; sq < 32; ++sq) {
        const int n = to_pdn(sq) - 1, y = n / 4, x = 2 * (3 - n % 4) + (y & 1);
        if (p.pieces(BLACK) & bit(sq)) b[x][y] = 2 | ((p.kings() & bit(sq)) ? 8 : 4);
        if (p.pieces(WHITE) & bit(sq)) b[x][y] = 1 | ((p.kings() & bit(sq)) ? 8 : 4);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const char* lib = argc > 1 ? argv[1] : "libregicide_cb.dylib";
#ifdef _WIN32
    HMODULE h = LoadLibraryA(lib);
    if (!h) {
        std::cerr << "LoadLibrary failed: error " << GetLastError() << '\n';
        return 1;
    }
    auto getmove = reinterpret_cast<GetMove>(reinterpret_cast<void*>(GetProcAddress(h, "getmove")));
    auto command = reinterpret_cast<EngineCommand>(reinterpret_cast<void*>(GetProcAddress(h, "enginecommand")));
#else
    void* h = dlopen(lib, RTLD_NOW);
    if (!h) {
        std::cerr << "dlopen failed: " << dlerror() << '\n';
        return 1;
    }
    auto getmove = reinterpret_cast<GetMove>(dlsym(h, "getmove"));
    auto command = reinterpret_cast<EngineCommand>(dlsym(h, "enginecommand"));
#endif
    if (!getmove || !command) return 1;

    char reply[1024];
    command("name", reply);
    std::cout << "engine: " << reply << '\n';

    // Game history as CheckerBoard sends it: FEN after the last conversion, then reversible king moves.
    if (command("set gamehist W:WK18:BK3 18-15 3-7 15-18 7-3", reply) != 1 ||
        command("set gamehist W:WK18:BK3 18-11", reply) != 0) {
        std::cerr << "set gamehist failed\n";
        return 1;
    }

    // Evaluation files: RGEV or RGNN by header; a missing file is refused and keeps the current eval.
    if (command("set evalfile " REGICIDE_SOURCE_DIR "/src/weights/eval.bin", reply) != 1 ||
        std::string(reply) != "linear" || command("set evalfile /nonexistent/net.bin", reply) != 0 ||
        command("set evalfile builtin", reply) != 1) {
        std::cerr << "set evalfile failed: " << reply << '\n';
        return 1;
    }

    // Loading a different book changes the move, preserves the selected mode and cannot manufacture a win claim.
    {
        const Position start;
        MoveList moves;
        generate_moves(start, moves);
        const auto builtin = Book::builtin()->probe(start);
        const Move chosen = (builtin == moves[1]) ? moves[2] : moves[1];
        Book custom;
        custom.add(Book::make_entry(start, chosen, 29999, 7));
        custom.finalize();
        const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto path = (std::filesystem::temp_directory_path() / ("regicide book " + stamp + ".bin")).string();
        if (!custom.save(path)) return 1;
        auto expect = [&](const std::string& cmd, const std::string& want) {
            return command(cmd.c_str(), reply) == 1 && reply == want;
        };
        auto plays = [&](Move m) {
            Position next = start;
            next.make_move(m);
            Board8x8 want, b;
            to_board(next, want);
            to_board(start, b);
            char str[1024] = "";
            int playnow = 1;  // off-book, the fallback is the first legal move
            unsigned char cbmove[512];
            return getmove(b, 2, 0.01, str, &playnow, 1, 0, cbmove) == 3 &&
                   std::memcmp(b, want, sizeof(Board8x8)) == 0;
        };
        const bool loaded = expect("get bookfile", "builtin") && expect("set book 0", "0") &&
                            expect("set bookfile " + path, "1") && expect("get bookfile", path) &&
                            expect("get book", "0") && plays(moves[0]);
        std::filesystem::remove(path);
        if (!loaded || !expect("set book 3", "3") || !plays(chosen) ||
            command(("set bookfile " + path).c_str(), reply) != 0 ||
            command("set bookfile " REGICIDE_SOURCE_DIR "/src/weights/eval.bin", reply) != 0 ||
            !expect("get bookfile", path) || !plays(chosen) || !expect("get avoidfile", "builtin") ||
            !expect("set bookfile builtin", std::to_string(Book::builtin()->size())) ||
            !expect("get bookfile", "builtin") || !plays(builtin.value_or(moves[0]))) {
            std::cerr << "book file selection failed: " << reply << '\n';
            return 1;
        }
    }

    // Avoid list: with every opening move but one avoided, that one is played; "set avoid 0" turns it off.
    {
        const Position start;
        MoveList list;
        generate_moves(start, list);
        Book avoid;
        for (std::size_t i = 0; i < list.size(); ++i)
            if (i != 3) avoid.add_avoid(Book::make_entry(start, list[i], 0, 1));
        avoid.finalize();
        const std::string path = (std::filesystem::temp_directory_path() / "regicide_cb_avoid.bin").string();
        avoid.save(path);
        Position expected = start;
        expected.make_move(list[3]);
        Board8x8 want, b;
        to_board(expected, want);
        to_board(start, b);
        char str[1024] = "";
        int playnow = 0;
        unsigned char cbmove[512];
        const bool loaded = command(("set avoidfile " + path).c_str(), reply) == 1 &&
                            std::string(reply) == std::to_string(list.size() - 1);
        getmove(b, 2, 0.01, str, &playnow, 1, 0, cbmove);
        std::filesystem::remove(path);
        if (!loaded || std::memcmp(b, want, sizeof(Board8x8)) != 0 || command("set avoid 0", reply) != 1 ||
            command("get avoid", reply) != 1 || std::string(reply) != "0" || command("set avoid 1", reply) != 1 ||
            command("set avoidfile builtin", reply) != 1 || command("set avoidfile /nonexistent.bin", reply) != 0) {
            std::cerr << "avoid list failed: " << reply << '\n';
            return 1;
        }
    }

    // Search parameters: known names are accepted (and set back to their defaults here), unknown ones rejected.
    if (command("set param tm_drop=40,tm_drop_factor=200", reply) != 1 || command("set param tm_drop=0", reply) != 1 ||
        command("set param no_such_param=1", reply) != 0) {
        std::cerr << "set param failed: " << reply << '\n';
        return 1;
    }

    // Malformed commands are answered as not handled; none may throw out of the library.
    for (const char* bad : {"set evalfile", "set avoidfile", "set bookfile", "set dbpath", "set param tm_soft=abc",
                            "set param tm_soft", "set", ""})
        if (command(bad, reply) != 0) {
            std::cerr << "malformed command accepted: '" << bad << "' -> " << reply << '\n';
            return 1;
        }

    // A search stopped before it has scored a move knows nothing: no win or loss claim (3 = unknown).
    {
        if (command("get book", reply) != 1) return 1;
        const std::string book = reply;
        command("set book 0", reply);
        Board8x8 b;
        to_board(Position(), b);
        char str[1024] = "";
        int playnow = 1;
        unsigned char cbmove[512];
        const int claim = getmove(b, 2, 0.01, str, &playnow, 1, 0, cbmove);
        if (claim != 3) {
            std::cerr << "a search stopped at once claims " << claim << '\n';
            return 1;
        }
        command(("set book " + book).c_str(), reply);
    }

    // A known loss is not conceded (CheckerBoard's early adjudication would end the game at once): B:W10:B2 loses
    // the last black man to 10x1 or 10x3, and getmove claims nothing; without a legal move it returns the loss.
    {
        auto claim_from = [&](const char* fen) {
            Position p;
            p.set_fen(fen);
            Board8x8 b;
            to_board(p, b);
            char str[1024] = "";
            int playnow = 0;
            unsigned char cbmove[512];
            return getmove(b, 2, 0.1, str, &playnow, 1, 0, cbmove);
        };
        const int lost = claim_from("B:W10:B2"), blocked = claim_from("B:W6,7,9,10,11:B2");
        if (lost != 3 || blocked != 2) {
            std::cerr << "a lost position claims " << lost << " (3 = unknown), no legal move " << blocked
                      << " (2 = loss)\n";
            return 1;
        }
    }

    // Claims hold under the game rules with the history CheckerBoard sends (review A round 6). getmove from FEN after
    // "set gamehist HIST" (none if empty); the return value, or -1 if the move played is not WANT (when given).
    auto claim = [&](const char* fen, const std::string& hist, const char* want = nullptr) {
        Position p;
        p.set_fen(fen);
        if (!hist.empty() && command(("set gamehist " + hist).c_str(), reply) != 1) return -1;
        Board8x8 b, expected;
        to_board(p, b);
        char str[1024] = "";
        int playnow = 0;
        unsigned char cbmove[512];
        const int c = getmove(b, p.side_to_move() == WHITE ? 1 : 2, 0.1, str, &playnow, 1, 0, cbmove);
        Move m;
        if (want) {
            if (!parse_move(p, want, m)) return -1;
            p.make_move(m);
            to_board(p, expected);
            if (std::memcmp(b, expected, sizeof(Board8x8)) != 0) return -1;
        }
        return c;
    };
    // Evaluation, book and avoid list as in the review (HCE, both off), set back afterwards.
    {
        if (command("get book", reply) != 1) return 1;
        const std::string book = reply;
        command("set evalfile hce", reply);
        command("set book 0", reply);
        command("set avoid 0", reply);
        // An immediate win is claimed (1).
        const int win = claim("B:W10:B6", "", "6x15");
        // The root is the third occurrence of the position: a draw already, no win claim, although the search
        // scores a win from the board.
        const std::string cycle = "W:WK2,K8,K12,K18,K20,K28,K29:BK13,K30 28-24 13-17 24-28 17-13 28-24 13-17 24-28";
        const int drawn_root = claim("W:WK2,K8,K12,K18,K20,K28,K29:BK13,K30", cycle + " 17-13");
        // One ply earlier, 17-13 makes that third occurrence: a draw claim (0).
        const int draw = claim("B:WK2,K8,K12,K18,K20,K28,K29:BK17,K30", cycle, "17-13");
        // Review A round 8: 6x15 takes White's last piece, a win whatever the no-progress count, also after 78 and
        // 77 king moves (no tables are loaded here).
        const std::string hist78 =
            "B:WK5:BK21,K30 30-26 5-1 26-23 1-6 23-18 6-9 21-17 9-6 17-14 6-2 14-17 2-7 17-22 7-2 18-23 2-6 23-26 6-9 "
            "22-17 9-5 26-23 5-9 23-19 9-5 19-15 5-9 17-13 9-5 15-10 5-1 13-9 1-5 10-14 5-1 9-5 1-6 14-17 6-1 17-21 1-6 "
            "21-25 6-2 25-22 2-6 22-18 6-10 18-23 10-14 23-19 14-17 19-15 17-21 5-9 21-25 9-5 25-22 15-10 22-25 10-6 "
            "25-22 6-1 22-26 5-9 26-23 1-5 23-19 9-14 19-16 14-10 16-12 10-7 12-8 7-10 8-11 10-6 11-15 5-1 15-10";
        const std::string hist77 = "W:WK5:BK21,K26" + hist78.substr(hist78.find(" 5-1"));
        const int mate78 = claim("B:WK10:BK1,K6", hist78, "6x15"), mate77 = claim("B:WK10:BK1,K6", hist77, "6x15");
        command("set evalfile builtin", reply);
        command(("set book " + book).c_str(), reply);
        command("set avoid 1", reply);
        std::cout << "claims: immediate win " << win << " (1), third-occurrence root " << drawn_root
                  << " (not 1), 17-13 completing it " << draw << " (0), mate after 78 king moves " << mate78
                  << " (1), after 77 " << mate77 << " (1)\n";
        if (win != 1 || drawn_root == 1 || draw != 0 || mate78 != 1 || mate77 != 1) return 1;
    }

    Position pos;
    int plies = 0;
    for (; plies < 200; ++plies) {
        MoveList list;
        generate_moves(pos, list);
        if (list.empty()) break;
        Board8x8 b;
        to_board(pos, b);
        char str[1024] = "";
        int playnow = 0;
        unsigned char cbmove[512];
        getmove(b, pos.side_to_move() == WHITE ? 1 : 2, 0.01, str, &playnow, plies == 0 ? 1 : 0, 0, cbmove);

        bool found = false;
        for (const Move& m : list) {
            Position next = pos;
            next.make_move(m);
            Board8x8 nb;
            to_board(next, nb);
            if (std::memcmp(nb, b, sizeof(Board8x8)) == 0) {
                pos = next;
                found = true;
                break;
            }
        }
        if (!found) {
            std::cerr << "ply " << plies << ": engine returned an illegal board from " << pos.fen() << '\n';
            return 1;
        }
    }
    std::cout << "played " << plies << " legal plies, final " << pos.fen() << '\n';

    // Database path: the first directory loads; the same directory under another spelling is accepted again; a
    // different one is refused (the tables of a running engine stay), and `get dbpath` still names the first.
    {
        const std::string dir = test_egdb::build("cb-api-test", 3);
        const std::string other = (std::filesystem::temp_directory_path() / "regicide-no-such-egdb").string();
        const bool ok = !dir.empty() && command(("set dbpath " + dir).c_str(), reply) == 1 && std::string(reply) == "3" &&
                        command(("set dbpath " + dir + "/.").c_str(), reply) == 1 &&
                        command(("set dbpath " + other).c_str(), reply) == 0 && command("get dbpath", reply) == 1 &&
                        std::string(reply) == dir && command("get dbpieces", reply) == 1 && std::string(reply) == "3";
        if (!ok) {
            test_egdb::remove(dir);
            std::cerr << "set dbpath failed: " << reply << '\n';
            return 1;
        }
        // B:WK3:BK1,K2 is a table win with MTC 6 (score 19994). After the 77 king moves of review A round 6 the
        // conversion comes too late for the no-progress limit: no win claim. Without that history it is claimed.
        const std::string hist77 =
            "W:WK23:BK1,K2 23-19 2-6 19-15 6-2 15-18 1-5 18-15 2-6 15-11 6-1 11-16 5-9 16-19 1-5 19-23 5-1 23-18 1-5 "
            "18-22 9-6 22-26 6-9 26-30 9-6 30-25 6-2 25-22 5-9 22-25 9-14 25-30 14-17 30-26 17-21 26-23 2-6 23-26 "
            "21-17 26-31 6-1 31-27 1-5 27-23 17-21 23-26 21-25 26-31 5-1 31-27 25-21 27-23 21-17 23-19 17-14 19-15 "
            "14-17 15-10 1-5 10-7 17-13 7-10 13-9 10-15 5-1 15-10 9-5 10-7 5-9 7-3 1-6 3-7 9-5 7-3 5-1 3-7 6-2 7-3";
        const int late = claim("B:WK3:BK1,K2", hist77), fresh = claim("B:WK3:BK1,K2", "");
        // B:WK10,K30:BK1,K6 has four pieces, outside the tables; its only move 6x15 reaches a 3-piece table win
        // (score SCORE_DB_WIN - 1, no distance). Claimed after 4 king moves; not after 38, which with that ply
        // reach half the no-progress window (38 + 1 >= 79 / 2).
        const int searched = claim("B:WK10,K30:BK1,K6", "B:WK3,K30:BK1,K6 1-5 3-7 5-1 7-10", "6x15");
        const int searched_late = claim(
            "B:WK10,K30:BK1,K6",
            "B:WK5,K21:BK6,K7 6-1 5-9 7-10 9-5 1-6 5-1 6-2 21-25 2-6 1-5 6-2 5-9 10-6 9-5 6-1 5-9 1-5 9-14 5-1 14-10 "
            "2-6 10-7 1-5 7-3 5-1 3-8 1-5 8-4 5-1 25-30 1-5 4-8 5-1 8-3 1-5 3-7 5-1 7-10",
            "6x15");
        // Review A round 7: after 1-5 White's 3-8 would make B:WK8:BK2,K5 for the third time.
        // Choosing 1-6 wins in the same distance without offering the draw.
        const int avoids_draw = claim("B:WK3:BK1,K2", "B:WK8:BK2,K5 5-1 8-3 1-5 3-8 5-1 8-3", "1-6");
        // The root is Win/3, but 19-23 permits a third occurrence. After 19-24 the first conversion
        // is four plies away. The same move can be claimed at 74 reversible plies but no longer at 75.
        const std::string tail =
            "2-6 11-8 5-9 8-3 9-5 3-7 5-1 7-2 6-10 2-6 10-7 6-9 1-5 9-6 7-2 6-1 5-9 1-6 9-13 6-1 2-7 1-6 7-11 "
            "6-1 11-15 1-6 13-17 6-9 15-18 9-5 18-23 5-9 17-22 9-5 22-26 5-1 26-31 1-6 23-19 6-9 19-15 9-14 "
            "31-26 14-17 26-23 17-14 15-11 14-17 11-8 17-21 23-27 21-25 8-11 25-22 27-24 22-18 11-8 18-23 8-12 "
            "23-18 24-20 18-15 20-16 15-10 16-19 10-7 19-23 7-11 23-19 11-16 19-23 16-11 23-19 11-16";
        const int alt74 = claim("B:WK16:BK12,K19", "B:WK11:BK2,K5 " + tail, "19-24");
        const int alt75 = claim("B:WK16:BK12,K19", "W:WK16:BK2,K5 16-11 " + tail, "19-24");
        // B:WK30:BK25,K26 is a table draw. A search stopped before it has scored a move (playnow already set) plays
        // its first root move: not one into a table win for White (the first generated, 25-21, is), and it claims
        // nothing (3).
        std::string stopped_move = "none";
        int stopped = -1;
        bool holds = false;
        {
            Position p;
            p.set_fen("B:WK30:BK25,K26");
            Board8x8 b;
            to_board(p, b);
            char str[1024] = "";
            int playnow = 1;
            unsigned char cbmove[512];
            stopped = getmove(b, 2, 0.1, str, &playnow, 1, 0, cbmove);
            MoveList list;
            generate_moves(p, list);
            for (const Move& m : list) {
                Position c = p;
                c.make_move(m);
                Board8x8 nb;
                to_board(c, nb);
                if (std::memcmp(nb, b, sizeof(Board8x8)) != 0) continue;
                stopped_move = move_to_string(m);
                holds = egdb::probe(c.pieces(BLACK), c.pieces(WHITE), c.kings(), c.side_to_move()) != egdb::Wld::Win;
            }
        }
        test_egdb::remove(dir);
        std::cout << "table win claims: after 77 king moves " << late << " (not 1), without history " << fresh
                  << " (1); searched table win after 4 king moves " << searched << " (1), after 38 " << searched_late
                  << " (not 1); avoids a drawing reply with 1-6 " << avoids_draw << " (1)\n"
                  << "19-24 after 74 king moves " << alt74 << " (1), after 75 " << alt75 << " (3)\n"
                  << "stopped at a table draw: " << stopped_move << (holds ? " keeps" : " gives up") << " the draw, "
                  << stopped << " (3)\n";
        if (late == 1 || fresh != 1 || searched != 1 || searched_late == 1 || avoids_draw != 1 || alt74 != 1 ||
            alt75 != 3 || !holds || stopped != 3)
            return 1;
    }
    return 0;
}
