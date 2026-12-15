#include "conversion.hpp"

#include <algorithm>
#include <cstdlib>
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

struct Choice {
    Move move;
    Position child;
    int mtc;
    int rank = NO_PROGRESS_PLIES;
};

// A reversible king step changes both coordinates by one. On an empty board
// the minimum number of steps is the larger of the two coordinate differences.
// Kings are interchangeable. By the triangle inequality an optimal assignment
// can leave every square common to the two sets in place.
int king_steps(Bitboard starts, Bitboard ends) {
    if (!starts) return 0;
    if (popcount(starts) > 3) return popcount(starts);  // cap the matching work
    const auto file = [](int s) { return 2 * (s % 4) + (row_of(s) & 1); };
    const int from = pop_lsb(starts);
    int best = NO_PROGRESS_PLIES;
    for (auto b = ends; b;) {
        const int to = pop_lsb(b);
        const int d = std::max(std::abs(row_of(from) - row_of(to)), std::abs(file(from) - file(to)));
        best = std::min(best, d + king_steps(starts, ends ^ bit(to)));
    }
    return best;
}

// Ignoring other men, mandatory captures and the order of these steps gives
// a lower bound. An odd number of plies gives the side to move one extra turn.
int moves_needed(const Position& p, const Position& q) {
    const Color us = p.side_to_move();
    const int odd = us != q.side_to_move();
    const auto steps = [&](Color c) {
        const Bitboard changed = p.kings(c) ^ q.kings(c);
        return king_steps(changed & p.kings(c), changed & q.kings(c));
    };
    const int a = steps(us), b = steps(~us);
    return std::max(2 * a - odd, 2 * b + odd);
}

// A small, bounded check for the emergency move. A positive result requires
// a concrete defence to *every* win-preserving continuation. Missing a more
// distant threat is possible, so a negative result never justifies a claim.
bool drawing_defence(const Position& p, const std::vector<Position>& twice, bool attack, int depth, int& budget) {
    if (!p.reversible_plies() || budget <= 0) return false;
    --budget;
    const auto side = p.side_to_move();
    if (p.reversible_plies() >= NO_PROGRESS_PLIES || std::ranges::find(twice, p) != twice.end())
        return has_capture(p, side) || quiet_targets(p, side);
    if (!depth || has_capture(p, side)) return false;
    if (p.reversible_plies() + depth < NO_PROGRESS_PLIES &&
        std::ranges::none_of(twice, [&](const Position& q) { return moves_needed(p, q) <= depth; }))
        return false;
    MoveList moves;
    generate_moves(p, moves);
    for (const auto& m : moves) {
        if (!attack && !(p.kings() & bit(m.from))) continue;
        Position q = p;
        q.make_move(m);
        if (attack && !lost(q)) continue;
        if (drawing_defence(q, twice, !attack, depth - 1, budget) != attack) return !attack;
        if (!budget) return false;
    }
    return attack && !moves.empty();
}

bool small_graph(const Position& root) {
    return popcount(root.kings()) <= 3 && (popcount(root.men(BLACK)) > 1 || popcount(root.men(WHITE)) > 1);
}

// Force a win-preserving capture, man move or terminal move before the clock expires. A board seen
// twice in the actual game is forbidden. We need no extra bans for the proof path: if a win exists
// in this graph, choosing a shortest forced route strictly decreases its remaining length on every
// edge, including every defensive reply. Such a strategy never visits a board twice along that route.
// This also makes the distance bounds local to this proof reusable across transpositions.
class Proof {
public:
    Proof(const std::vector<Position>& twice, const std::function<bool()>& stop) : twice_(twice), stop_(stop) {
        for (const auto& p : twice) {
            const int d = distance(p);
            if (d >= 0) {
                first_block_ = std::min(first_block_, d);
                blocks_.emplace_back(p, d);
            }
        }
    }

    // A strictly descending route can meet a blocked board only if it has time
    // to move all kings to their target squares, respecting the side to move.
    bool clear(const Position& p, int d) const {
        if (d < 0 || std::ranges::find(twice_, p) != twice_.end()) return false;
        if (d <= first_block_) return true;
        for (const auto& [q, blocked] : blocks_) {
            if (blocked >= d) continue;
            if (blocked + moves_needed(p, q) <= d) return false;
        }
        return true;
    }

    // Check the table's existing descending routes before looking for a detour.
    // A success is a proof at the stated bound. A failure here only rules out
    // this strategy for that clock, so store it separately from general failures.
    bool descend(const Position& p, bool attacker, int d, int left) {
        if (d == 0 && !attacker && !has_capture(p, p.side_to_move()) && !quiet_targets(p, p.side_to_move())) return true;
        if (left < 0 || d < 0 || std::ranges::find(twice_, p) != twice_.end()) return false;
        if (d <= left && clear(p, d)) return true;
        left = std::min(left, d);
        auto& bound = memo_[p];
        if (bound.win <= left) return true;
        if (bound.detour >= left || out_of_work()) return false;
        MoveList moves;
        generate_moves(p, moves);
        bool succeeds = !attacker;
        for (const Move& m : moves) {
            Position c = p;
            c.make_move(m);
            if (attacker && !lost(c)) continue;
            const int cd = c.reversible_plies() ? distance(c) : 0;
            const bool wins = !c.reversible_plies() || (cd < d && descend(c, !attacker, cd, left - 1));
            if (incomplete) return false;
            if (wins == attacker) {
                succeeds = wins;
                break;
            }
        }
        if (succeeds) bound.win = left;
        else bound.detour = left;
        return succeeds;
    }

    // With trailing men, MTC is a poor lower bound: a man can reset the clock
    // without advancing the leader. At most three kings give at most 29,760
    // boards with these men fixed, both turns included. Solve this graph once
    // instead of searching it again for each possible remaining clock.
    bool solve_small(std::vector<Choice>& choices, Color us, int window) {
        struct Node {
            Position board;
            int incoming = -1, pending = 0, rank = NO_PROGRESS_PLIES;
        };
        struct Edge {
            int parent, next;
        };
        std::vector<Node> nodes;
        std::vector<Edge> edges;
        std::vector<int> ready, roots;
        std::unordered_map<Position, int, Hash> ids;
        auto index = [&](const Position& p) {
            if (std::ranges::find(twice_, p) != twice_.end()) return -1;
            const auto [it, fresh] = ids.try_emplace(p, int(nodes.size()));
            if (fresh) nodes.push_back({p});
            return it->second;
        };
        for (const auto& c : choices) roots.push_back(index(c.child));
        for (int i = 0; i < int(nodes.size()); ++i) {
            if (out_of_work()) return false;
            const Position p = nodes[i].board;
            const bool attack = p.side_to_move() == us;
            MoveList moves;
            generate_moves(p, moves);
            for (const Move& m : moves) {
                Position q = p;
                q.make_move(m);
                if (attack && !lost(q)) continue;
                if (!q.reversible_plies() ||
                    (!has_capture(q, q.side_to_move()) && !quiet_targets(q, q.side_to_move()))) {
                    if (attack) {
                        nodes[i].rank = 0;
                        break;
                    }
                    continue;
                }
                // For the defender a blocked child is a drawing resource:
                // count it as a reply, but it will never propagate a win.
                ++nodes[i].pending;
                const int child = index(q);
                if (child >= 0) {
                    edges.push_back({i, nodes[child].incoming});
                    nodes[child].incoming = int(edges.size()) - 1;
                }
            }
            if (!attack && !nodes[i].pending) nodes[i].rank = 0;
            if (!nodes[i].rank) ready.push_back(i);
        }
        // Breadth first from progress and terminal moves. The attacker needs
        // one child, the defender all of them. Unresolved cycles remain draws.
        for (std::size_t i = 0; i < ready.size(); ++i) {
            if ((i & 255) == 0 && stop_()) return false;
            const Node& child = nodes[ready[i]];
            if (child.rank + 2 >= window) break;
            for (int j = child.incoming; j >= 0; j = edges[j].next) {
                const int k = edges[j].parent;
                Node& parent = nodes[k];
                if (parent.rank < NO_PROGRESS_PLIES) continue;
                if (parent.board.side_to_move() != us && --parent.pending) continue;
                parent.rank = child.rank + 1;
                ready.push_back(k);
            }
        }
        for (std::size_t i = 0; i < roots.size(); ++i)
            if (roots[i] >= 0) choices[i].rank = nodes[roots[i]].rank + 1;
        return true;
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
        if (d <= left && clear(p, d)) return true;
        // With at most one man per colour every man move advances a leading man. MTC then counts
        // just the reversible plies and possibly a final immobilisation, which costs no clock ply.
        if (d > left + 1 && popcount(p.men(BLACK)) <= 1 && popcount(p.men(WHITE)) <= 1) return false;
        auto& bound = memo_[p];
        if (left >= bound.win) return true;
        if (left <= bound.fail) return false;
        if (out_of_work()) return false;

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
    bool out_of_work() {
        incomplete = ++expanded_ > MAX_EXPANSIONS || ((expanded_ & 127) == 1 && stop_());
        return incomplete;
    }
    struct Hash {
        std::size_t operator()(const Position& p) const { return p.key(); }
    };
    struct Bounds {
        int fail = -1;
        int win = NO_PROGRESS_PLIES;
        int detour = -1;
    };
    const std::vector<Position>& twice_;
    const std::function<bool()>& stop_;
    int first_block_ = NO_PROGRESS_PLIES;
    std::vector<std::pair<Position, int>> blocks_;
    int expanded_ = 0;
    // Use the full board and turn for equality. The clock is represented by each bound's horizon.
    std::unordered_map<Position, Bounds, Hash> memo_;
};

}  // namespace

void avoid_short_draws(const Position& root, const std::vector<Position>& twice, std::vector<Move>& moves) {
    if (moves.size() < 2 || (twice.empty() && root.reversible_plies() + 6 < NO_PROGRESS_PLIES)) return;
    int budget = 256;
    for (const int depth : {3, 5}) {
        std::vector<Move> keep;
        for (const Move& m : moves) {
            Position p = root;
            p.make_move(m);
            if (!drawing_defence(p, twice, false, depth, budget)) keep.push_back(m);
            if (!budget) return;
        }
        if (keep.empty()) return;
        moves = std::move(keep);
        if (moves.size() < 2) return;
    }
}

std::pair<Move, Score> prove_conversion(const Position& root, const std::vector<Move>& moves,
                                       const std::vector<Position>& twice, Move fallback,
                                       const std::function<bool()>& stop) {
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
    std::stable_sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) { return a.mtc < b.mtc; });
    // Check *all* history-independent routes before entering an interruptible proof.
    for (const Choice& c : choices)
        if (c.mtc >= 0 && c.mtc + 1 < window && proof.clear(c.child, c.mtc))
            return {c.move, SCORE_DB_WIN - c.mtc - 1};
    std::vector<Move> reserve{fallback};
    for (const auto& c : choices)
        if (c.move != fallback) reserve.push_back(c.move);
    avoid_short_draws(root, twice, reserve);
    fallback = reserve.front();
    for (const Choice& c : choices) {
        const int left = std::min(window - 2, c.mtc);
        if (proof.descend(c.child, false, c.mtc, left))
            return {c.move, SCORE_DB_WIN - std::max(0, left + 1)};
        if (proof.incomplete) return {fallback, SCORE_KNOWN_WIN - 1};
    }
    if (small_graph(root)) {
        if (!proof.solve_small(choices, root.side_to_move(), window)) return {fallback, SCORE_KNOWN_WIN - 1};
        const auto best = std::ranges::min_element(choices, {}, &Choice::rank);
        if (best == choices.end() || best->rank >= window) return {fallback, SCORE_DRAW};
        return {best->move, SCORE_DB_WIN - best->rank};
    }
    for (int d = 0; d < window; ++d) {
        for (const Choice& c : choices) {
            if (proof.force(c.child, false, c.mtc, d - 1)) return {c.move, SCORE_DB_WIN - d};
            if (proof.incomplete) return {fallback, SCORE_KNOWN_WIN - 1};
        }
    }
    return {fallback, SCORE_DRAW};
}

std::optional<Move> saving_defence(const Position& root, const std::vector<Move>& moves,
                                   const std::vector<Position>& twice, const std::function<bool()>& stop) {
    Proof proof(twice, stop);
    const int window = NO_PROGRESS_PLIES - root.reversible_plies();
    // If there is no time to finish the graph, still take a short defence
    // we can verify directly. An inconclusive check leaves the table move.
    auto emergency = [&]() -> std::optional<Move> {
        int budget = 256;
        for (const auto& m : moves) {
            Position q = root;
            q.make_move(m);
            if (drawing_defence(q, twice, true, 5, budget)) return m;
            if (!budget) break;
        }
        return std::nullopt;
    };
    std::vector<Choice> choices;
    for (const auto& m : moves) {
        Position q = root;
        q.make_move(m);
        if (!q.reversible_plies()) continue;  // resets into a fresh clock win
        const int d = distance(q);
        if (proof.descend(q, true, d, window - 2)) continue;
        if (proof.incomplete) return emergency();
        choices.push_back({m, q, d});
    }
    // Only a complete refutation of the opponent's winning routes justifies
    // choosing a defence. A work limit or interrupt is inconclusive.
    if (!choices.empty() && small_graph(root)) {
        if (!proof.solve_small(choices, ~root.side_to_move(), window)) return emergency();
        for (const auto& c : choices)
            if (c.rank >= window) return c.move;
    } else {
        for (const auto& c : choices) {
            if (proof.force(c.child, true, c.mtc, window - 2)) continue;
            if (proof.incomplete) return emergency();
            return c.move;
        }
    }
    return std::nullopt;
}

}  // namespace regicide
