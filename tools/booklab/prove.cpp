// Find a forced route to a win or a non-loss in the WLD tables. A failed bounded search says nothing about
// the game result. booklab_verify independently checks the certificate against the played game.
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "claim_options.hpp"
#include "egdb/egdb.hpp"
#include "movegen.hpp"

using namespace regicide;

namespace {

struct Hash {
    std::size_t operator()(const Position& p) const { return p.key(); }
};

// A table index collision can lose work but must never supply a proof. Compare the full board and turn.
struct Entry {
    Bitboard black = 0, white = 0, kings = 0;
    Color turn = BLACK;
    std::int8_t fail = -1, win = 100;
    std::uint8_t hint = 255;

    bool matches(const Position& p) const {
        return black == p.pieces(BLACK) && white == p.pieces(WHITE) && kings == p.kings() && turn == p.side_to_move();
    }
};

struct Witness {
    int depth;
    int choice;
};

struct Limit {};

class Prover {
public:
    Prover(Color goal, std::uint64_t budget, unsigned cache_bits, const ClaimOptions& options)
        : goal_(goal), budget_(budget), pieces_(options.limit(available_)), hold_(options.hold),
          table_(std::size_t{1} << cache_bits) {}

    // Only non-captures use depth. Every edge decreases either the material or the depth, including
    // captures at the horizon. The chosen side needs one successful move, its opponent all of them.
    bool solve(const Position& p, int depth) {
        if (visits >= budget_) throw Limit{};
        ++visits;
        if (p.piece_count() <= available_) {
            const bool succeeds = acceptable(p);
            // A larger table can prune a failed branch, but --to-six must
            // demonstrate the continuation to a smaller leaf on success.
            if (!succeeds || p.piece_count() <= pieces_) return succeeds;
        }
        auto& slot = table_[p.key() & (table_.size() - 1)];
        Entry e{p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move()};
        if (slot.matches(p)) {
            if (depth >= slot.win) return true;
            if (depth <= slot.fail) return false;
            e = slot;
        }
        const bool attack = p.side_to_move() == goal_;
        MoveList moves;
        generate_moves(p, moves);
        if (moves.empty()) return !attack;
        const int cost = !moves[0].is_capture();
        if (cost > depth) return false;
        // Try a previous witness or refutation first, then exchanges for the attacker and quiet
        // defences for the defender. Ordering does not eliminate any legal alternative.
        std::array<int, MoveList::CAPACITY> order;
        int front = 0, back = int(moves.size());
        if (e.hint < moves.size()) order[front++] = e.hint;
        for (int i = 0; i < int(moves.size()); ++i) {
            if (i == e.hint) continue;
            Position q = p;
            q.make_move(moves[i]);
            if (!cost || has_capture(q, q.side_to_move()) == attack)
                order[front++] = i;
            else
                order[--back] = i;
        }
        bool success = !attack;
        for (int i = 0; i < int(moves.size()); ++i) {
            Position q = p;
            q.make_move(moves[order[i]]);
            if (solve(q, depth - cost) == attack) {
                success = attack;
                e.hint = std::uint8_t(order[i]);
                break;
            }
        }
        if (success) {
            e.win = std::int8_t(depth);
            // Only the attacker's non-forced choices need storage. Preserve the shortest witness
            // even if a table slot was replaced during a longer search.
            if (attack && moves.size() > 1) {
                const Witness w{depth, int(e.hint)};
                auto [it, added] = witnesses_.try_emplace(p, w);
                if (!added && depth < it->second.depth) it->second = w;
            }
        } else {
            e.fail = std::int8_t(depth);
        }
        slot = e;
        return success;
    }

    void emit(const Position& p) {
        if (!emitted_.insert(p).second) return;
        const char winner = goal_ == BLACK ? 'B' : 'W';
        if (p.piece_count() <= pieces_) {
            if (!acceptable(p)) throw std::runtime_error("invalid WLD leaf");
            std::cout << p.fen() << (hold_ ? "\thold\t" : "\tWLD\t") << winner << '\n';
            return;
        }
        MoveList list;
        generate_moves(p, list);
        if (list.empty()) {
            if (p.side_to_move() == goal_) throw std::runtime_error("invalid terminal leaf");
            std::cout << p.fen() << "\timmobile\t" << winner << '\n';
            return;
        }
        const int choice = p.side_to_move() == goal_ && list.size() > 1 ? witnesses_.at(p).choice : -1;
        for (int i = 0; i < int(list.size()); ++i) {
            if (choice >= 0 && choice != i) continue;
            Position q = p;
            q.make_move(list[i]);
            std::cout << p.fen() << '\t' << move_text(p, list[i]) << '\t' << q.fen() << '\n';
            emit(q);
        }
    }

    std::uint64_t visits = 0;

private:
    bool acceptable(const Position& p) const {
        const auto v = egdb::probe_for_play(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move());
        if (v == egdb::Wld::Unknown) throw std::runtime_error("missing WLD value at " + p.fen());
        return (hold_ && v == egdb::Wld::Draw) ||
               v == (p.side_to_move() == goal_ ? egdb::Wld::Win : egdb::Wld::Loss);
    }

    Color goal_;
    std::uint64_t budget_;
    const int available_ = egdb::max_pieces();
    const int pieces_;
    const bool hold_;
    std::vector<Entry> table_;
    std::unordered_map<Position, Witness, Hash> witnesses_;
    std::unordered_set<Position, Hash> emitted_;
};

std::uint64_t number(std::string_view s) {
    std::uint64_t n;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    if (ec != std::errc{} || end != s.data() + s.size()) throw std::runtime_error("invalid numeric limit");
    return n;
}

}  // namespace

int main(int argc, char** argv) try {
    const ClaimOptions options(argc, argv);
    if ((argc != 6 && argc != 7) || (std::string_view(argv[2]) != "B" && std::string_view(argv[2]) != "W"))
        throw std::runtime_error("usage: booklab_prove DB_DIR B|W FEN MAX_QUIET MAX_VISITS [CACHE_BITS] "
                                 "[--hold] [--to-six] > proof.tsv");
    Position p;
    const auto depth = number(argv[4]), budget = number(argv[5]);
    const auto bits = argc == 7 ? number(argv[6]) : 21;
    if (bits > 26) throw std::runtime_error("cache bits must be in 0..26");
    if (!p.set_fen(argv[3]) || depth > 78 || !budget) throw std::runtime_error("bad position or limit");
    if (!egdb::init(argv[1], 0) || egdb::max_pieces() < 2) throw std::runtime_error("cannot load WLD tables");
    Prover proof(argv[2][0] == 'B' ? BLACK : WHITE, budget, unsigned(bits), options);
    try {
        for (int d = 0; d <= int(depth); ++d) {
            if (!proof.solve(p, d)) continue;
            proof.emit(p);
            std::cout.flush();
            if (!std::cout) throw std::runtime_error("certificate write failed");
            std::cerr << (options.hold ? "hold certificate from " : "certificate from ") << p.fen()
                      << " quiet " << d << " visits " << proof.visits << '\n';
            return 0;
        }
    } catch (const Limit&) {
        std::cerr << "visit limit reached\n";
    }
    std::cerr << "unresolved " << p.fen() << '\n';
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
