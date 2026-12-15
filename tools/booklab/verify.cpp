// Verify a win or hold certificate with the match referee. This executable deliberately does not link
// the engine, and reconstructs every legal reply, successor, terminal result and WLD lookup.
#include <algorithm>
#include <bit>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "checkers.hpp"
#include "claim_options.hpp"
#include "egdb/egdb.hpp"

namespace {

using cbt::Board;
using cbt::Color;
using regicide::egdb::Wld;

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

regicide::Bitboard engine_squares(std::uint32_t pdn) {
    regicide::Bitboard result = 0;
    for (; pdn; pdn &= pdn - 1) result |= regicide::bit(regicide::from_pdn(1 + std::countr_zero(pdn)));
    return result;
}

struct Row {
    std::string move, target;
};
struct Node {
    std::vector<Row> rows;
    bool visiting = false;
    int checked = -1;
};

class Check {
public:
    Check(Color goal, const ClaimOptions& options)
        : goal_(goal), pieces_(options.limit(regicide::egdb::max_pieces())), hold_(options.hold) {}

    void read(std::istream& file) {
        for (std::string line; std::getline(file, line);) {
            std::istringstream input(line);
            std::string fen, extra;
            Row row;
            require(bool(input >> fen >> row.move >> row.target) && !(input >> extra), "bad row: " + line);
            nodes_[fen].rows.push_back(std::move(row));
        }
        require(file.eof() && !file.bad() && !nodes_.empty(), "empty or unreadable certificate");
    }

    void run(Board board, const std::string& text) {
        std::vector<cbt::Move> played;
        std::string error;
        const auto end = cbt::play_moves(board, text, &played, &error);
        require(end.has_value(), "illegal history: " + error);
        int quiet = 0;
        for (const auto& m : played) {
            require(quiet < 79 && ++past_[board.fen()] < 3, "game had already ended in a draw");
            quiet = board.is_conversion(m) ? 0 : quiet + 1;
            board = board.after(m);
        }
        visit(board, quiet);
        require(visited_ == nodes_.size(), "certificate has unreachable rows");
        std::cout << (hold_ ? "verified hold " : "verified ") << (goal_ == Color::Black ? 'B' : 'W')
                  << " from " << board.fen() << " after " << played.size() << " plies, "
                  << visited_ << " boards, " << replies_ << " defensive replies, "
                  << wld_ << " WLD and " << terminal_ << " terminal leaves\n";
    }

private:
    void visit(const Board& b, int quiet) {
        const auto fen = b.fen();
        const auto it = nodes_.find(fen);
        require(it != nodes_.end(), "missing board " + fen);
        Node& n = it->second;
        require(!n.visiting, "cycle at " + fen);
        // Acyclic play cannot revisit a board on the proof path. For a transposition the path with
        // the higher no-progress count is the harder one. Always check it, whichever arrived first.
        if (n.checked >= quiet) return;
        const bool first = n.checked < 0;
        if (first) ++visited_;
        n.visiting = true;
        auto moves = b.legal_moves();
        const auto& row = n.rows.front();
        const std::string winner = goal_ == Color::Black ? "B" : "W";
        const bool leaf = row.move == "WLD" || (hold_ && row.move == "hold");
        if (moves.empty()) {
            require(b.stm != goal_ && n.rows.size() == 1 && (row.move == "immobile" || leaf) &&
                        row.target == winner, "wrong terminal result at " + fen);
            if (first) ++terminal_;
        } else {
            const auto old = past_.find(fen);
            require(quiet < 79 && (old == past_.end() || old->second < 2), "rule draw at " + fen);
            if (leaf) {
                // Earlier repetition or a shorter clock can turn a table win
                // into a draw, which is sufficient only for a hold certificate.
                require(n.rows.size() == 1 && row.target == winner && (hold_ || !quiet) &&
                            std::popcount(b.occupied()) <= pieces_, "invalid WLD leaf " + fen);
                const auto result = regicide::egdb::probe_for_play(
                    engine_squares(b.black), engine_squares(b.white), engine_squares(b.kings),
                    b.stm == Color::Black ? regicide::BLACK : regicide::WHITE);
                const bool won = result == (b.stm == goal_ ? Wld::Win : Wld::Loss);
                require(won || (hold_ && row.move == "hold" && result == Wld::Draw),
                        "WLD does not support the result at " + fen);
                if (first) ++wld_;
            } else {
                const bool defence = b.stm != goal_;
                require(n.rows.size() == (defence ? moves.size() : 1), "wrong number of moves at " + fen);
                if (defence && first) replies_ += moves.size();
                for (const auto& edge : n.rows) {
                    const auto m = cbt::parse_move(b, edge.move);
                    require(m.has_value(), "illegal move " + edge.move + " at " + fen);
                    auto next = std::ranges::find_if(moves, [&](const auto& x) { return m->same_effect(x); });
                    require(next != moves.end(), "duplicate reply at " + fen);
                    const Board child = b.after(*next);
                    require(child.fen() == edge.target, "wrong successor at " + fen);
                    visit(child, b.is_conversion(*next) ? 0 : quiet + 1);
                    moves.erase(next);
                }
            }
        }
        n.visiting = false;
        n.checked = quiet;
    }

    Color goal_;
    const int pieces_;
    const bool hold_;
    std::unordered_map<std::string, int> past_;
    std::unordered_map<std::string, Node> nodes_;
    std::size_t visited_ = 0, replies_ = 0, wld_ = 0, terminal_ = 0;
};

}  // namespace

int main(int argc, char** argv) try {
    const ClaimOptions options(argc, argv);
    if ((argc != 5 && argc != 6) || (std::string_view(argv[2]) != "B" && std::string_view(argv[2]) != "W"))
        throw std::runtime_error("usage: booklab_verify DB_DIR B|W startpos|FEN proof.tsv [played-moves.txt] "
                                 "[--hold] [--to-six]");
    Board start = Board::start();
    if (std::string_view(argv[3]) != "startpos") {
        const auto b = Board::from_fen(argv[3]);
        require(b.has_value() && b->fen() == argv[3], "expected a canonical start FEN");
        start = *b;
    }
    require(regicide::egdb::init(argv[1], 0) && regicide::egdb::max_pieces() >= 2, "cannot load WLD tables");
    Check check(argv[2][0] == 'B' ? Color::Black : Color::White, options);
    std::ifstream certificate(argv[4]);
    check.read(certificate);
    std::string moves;
    if (argc == 6) {
        std::ifstream input(argv[5]);
        for (std::string line; std::getline(input, line);) moves += line + " ";
        require(input.eof() && !input.bad() && !moves.empty(), "empty or unreadable move list");
    }
    check.run(start, moves);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
