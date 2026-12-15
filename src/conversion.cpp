#include "conversion.hpp"

#include <algorithm>
#include <unordered_map>

#include "egdb/egdb.hpp"
#include "movegen.hpp"
#include "search.hpp"

namespace regicide {
namespace {

// The proof is a bounded supplement to a table move, even if the caller supplied no time limit.
constexpr int MAX_EXPANSIONS = 32768;

int distance(const Position& p) {
    return egdb::conversion_bound(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move());
}

bool lost(const Position& p) {
    return egdb::probe_for_play(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move()) == egdb::Wld::Loss;
}

// Force a win-preserving capture, man move or terminal move before the clock expires. A board seen
// twice in the actual game is forbidden. We need no extra bans for the proof path: if a win exists
// in this graph, choosing a shortest forced route strictly decreases its remaining length on every
// edge, including every defensive reply. Such a strategy never visits a board twice along that route.
// This also makes the distance bounds local to this proof reusable across transpositions.
class Proof {
public:
    Proof(const std::vector<Position>& twice, const std::function<bool()>& stop) : twice_(twice), stop_(stop) {
        for (const auto& p : twice)
            if (const int d = distance(p); d >= 0) first_block_ = std::min(first_block_, d);
    }

    // Below the smallest blocked distance, a decreasing MTC strategy never hits the game history.
    // At equal distance only this board itself can be blocked.
    bool clear(const Position& p, int d) const {
        return d >= 0 && d <= first_block_ && std::ranges::find(twice_, p) == twice_.end();
    }

    // The board has the correct WLD result. 'left' counts quiet, nonterminal king plies still
    // permitted BEFORE progress. A last-ply block wins even at the draw threshold.
    bool force(const Position& p, bool attacker, int d, int left) {
        if (d == 0 && !attacker && !has_capture(p, p.side_to_move()) && !quiet_targets(p, p.side_to_move())) return true;
        if (left < 0 || std::ranges::find(twice_, p) != twice_.end()) return false;
        if (d < 0) {
            incomplete = true;
            return false;
        }
        // Following decreasing MTC values cannot reach a forbidden board of equal or greater distance.
        if (d <= left && d <= first_block_) return true;
        // With at most one man per colour every man move advances a leading man. MTC then counts
        // just the reversible plies and possibly a final immobilisation, which costs no clock ply.
        if (d > left + 1 && popcount(p.men(BLACK)) <= 1 && popcount(p.men(WHITE)) <= 1) return false;
        auto& bound = memo_[p];
        if (left >= bound.win) return true;
        if (left <= bound.fail) return false;
        if (++expanded_ > MAX_EXPANSIONS || ((expanded_ & 127) == 1 && stop_())) {
            incomplete = true;
            return false;
        }

        MoveList moves;
        generate_moves(p, moves);
        bool succeeds = !attacker;
        for (const Move& move : moves) {
            Position child = p;
            child.make_move(move);
            // From a table loss every legal reply preserves our win. The winner must choose one.
            if (attacker && !lost(child)) continue;
            const bool wins = !child.reversible_plies() || force(child, !attacker, distance(child), left - 1);
            if (incomplete) return false;
            if (wins == attacker) {
                succeeds = wins;
                break;
            }
        }
        if (succeeds)
            bound.win = std::min(bound.win, left);
        else
            bound.fail = std::max(bound.fail, left);
        return succeeds;
    }

    bool incomplete = false;

private:
    struct Hash {
        std::size_t operator()(const Position& p) const { return p.key(); }
    };
    struct Bounds {
        int fail = -1;
        int win = NO_PROGRESS_PLIES;
    };
    const std::vector<Position>& twice_;
    const std::function<bool()>& stop_;
    int first_block_ = NO_PROGRESS_PLIES;
    int expanded_ = 0;
    // Use the full board and turn for equality. The clock is represented by each bound's horizon.
    std::unordered_map<Position, Bounds, Hash> memo_;
};

}  // namespace

std::pair<Move, Score> prove_conversion(const Position& root, const std::vector<Move>& moves,
                                       const std::vector<Position>& twice, Move fallback,
                                       const std::function<bool()>& stop) {
    struct Choice {
        Move move;
        Position child;
        int mtc;
    };
    Proof proof(twice, stop);
    const int window = NO_PROGRESS_PLIES - root.reversible_plies();
    std::vector<Choice> choices;
    for (const Move& m : moves) {
        Position c = root;
        c.make_move(m);
        if (!lost(c)) continue;
        if (!c.reversible_plies()) return {m, SCORE_DB_WIN};
        const int d = distance(c);
        if (m == fallback && d > 0 && d + 1 < window && proof.clear(c, d))
            return {m, SCORE_DB_WIN - d - 1};
        choices.push_back({m, c, d});
    }
    for (int d = 0; d < window; ++d) {
        for (const Choice& c : choices) {
            if (proof.force(c.child, false, c.mtc, d - 1)) return {c.move, SCORE_DB_WIN - d};
            if (proof.incomplete) return {fallback, SCORE_KNOWN_WIN - 1};
        }
    }
    return {fallback, SCORE_DRAW};
}

}  // namespace regicide
