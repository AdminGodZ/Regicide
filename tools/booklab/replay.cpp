// booklab_replay: replays games with the engine's own rules (Position, parse_move) for the theory table.
//
// stdin, one game per line:  GID <TAB> FEN (empty = start position) <TAB> moves (PDN notation, space separated)
// stdout:
//   P <TAB> GID <TAB> ply <TAB> key (hex) <TAB> move    for every move played (ply 0 = the game's first position)
//   F <TAB> key <TAB> FEN                               the first time a position is seen
//   E <TAB> GID <TAB> ply <TAB> token                   illegal or unparsable move (the rest of that game is skipped)
//   A <TAB> GID <TAB> ply <TAB> token                   token matches several capture routes (first one used)
//   Z <TAB> GID <TAB> plies <TAB> FEN                   the position after the last move (end of each game)
// --match omits F/P, rejects play past a rule ending and appends the ending (or "live") to Z.
// With --match --adjudicate-egdb DIR, Z also recognises "egdb <PDN result>".
// Moves are printed with booklab::move_text (captures with their full jump path).
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "adjudication.hpp"
#include "movegen.hpp"
#include "position.hpp"
#include "movetext.hpp"

using namespace regicide;

int main(int argc, char** argv) {
    const bool with_tables = argc == 4 && std::string_view(argv[2]) == "--adjudicate-egdb";
    const bool match = (argc == 2 || with_tables) && std::string_view(argv[1]) == "--match";
    if (argc != 1 && !match) {
        std::cerr << "usage: booklab_replay [--match [--adjudicate-egdb DIR]]\n";
        return 2;
    }
    cbt::GameTables tables;
    if (with_tables && !tables.load(argv[3])) {
        std::cerr << "cannot load adjudication tables\n";
        return 2;
    }
    std::ios::sync_with_stdio(false);
    std::unordered_set<Key> seen;
    std::string line;
    char hex[17];
    while (std::getline(std::cin, line)) {
        const auto t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const auto t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        const std::string gid = line.substr(0, t1), fen = line.substr(t1 + 1, t2 - t1 - 1);
        Position pos;
        if (!fen.empty() && !pos.set_fen(fen)) {
            std::cout << "E\t" << gid << "\t0\tFEN:" << fen << '\n';
            continue;
        }
        std::istringstream in(line.substr(t2 + 1));
        std::string tok;
        int ply = 0;
        std::string_view end = "live";
        std::vector<Position> window;
        if (match) window.push_back(pos);
        while (in >> tok) {
            if (end != "live") {
                std::cout << "E\t" << gid << '\t' << ply << "\tmove after " << end << '\n';
                break;
            }
            Move m;
            if (!parse_move(pos, tok, m)) {
                std::cout << "E\t" << gid << '\t' << ply << '\t' << tok << '\n';
                break;
            }
            if (booklab::matching_moves(pos, tok) > 1)  // the game record itself does not say which capture route
                std::cout << "A\t" << gid << '\t' << ply << '\t' << tok << '\n';
            if (!match) {
                std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)pos.key());
                if (seen.insert(pos.key()).second) std::cout << "F\t" << hex << '\t' << pos.fen() << '\n';
                std::cout << "P\t" << gid << '\t' << ply << '\t' << hex << '\t' << booklab::move_text(pos, m) << '\n';
            }
            pos.make_move(m);
            ++ply;
            if (match) {
                // Use the engine board here, independently of the match referee.
                // An immobilising move wins even at the no-progress boundary.
                if (!pos.reversible_plies()) window.clear();
                const auto turn = pos.side_to_move();
                if (!has_capture(pos, turn) && !quiet_targets(pos, turn)) end = "no legal moves";
                else if (std::count(window.begin(), window.end(), pos) >= 2) end = "repetition";
                else if (pos.reversible_plies() >= 79) end = "no progress";
                else if (tables.wld && pos.piece_count() <= tables.wld) {
                    const auto v = tables.probe(pos.pieces(BLACK), pos.pieces(WHITE), pos.kings(), turn,
                                                pos.reversible_plies());
                    if (v == egdb::Wld::Draw) end = "egdb 1/2-1/2";
                    else if (v != egdb::Wld::Unknown)
                        end = (v == egdb::Wld::Win) == (turn == BLACK) ? "egdb 1-0" : "egdb 0-1";
                }
                window.push_back(pos);
            }
        }
        std::cout << "Z\t" << gid << '\t' << ply << '\t' << pos.fen();
        if (match) std::cout << '\t' << end;
        std::cout << '\n';
    }
    return 0;
}
