#include "search.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <thread>

#include "conversion.hpp"
#include "egdb/egdb.hpp"
#include "movegen.hpp"
#include "nnue.hpp"

namespace regicide {

namespace {

static_assert(NO_PROGRESS_PLIES == egdb::MATCH_DRAW_PLIES);

using Clock = std::chrono::steady_clock;

egdb::Wld game_value(const Position& p) {
    return egdb::probe_for_play(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move());
}

int conversion_plies(const Position& p) {
    return egdb::conversion_bound(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move());
}

std::int64_t elapsed_ms(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

// Proven-win scores are stored relative to the node so they stay valid at other plies.
Score score_to_tt(Score s, int ply) { return s >= SCORE_KNOWN_WIN ? s + ply : s <= -SCORE_KNOWN_WIN ? s - ply : s; }
Score score_from_tt(Score s, int ply) { return s >= SCORE_KNOWN_WIN ? s - ply : s <= -SCORE_KNOWN_WIN ? s + ply : s; }

// `c` is the position after a quiet move, with a capture forced on the opponent. For each capture they can choose:
// the pieces our largest recapture takes at once, minus the pieces theirs takes. Returns the smallest, their best
// choice. Kings count as one piece. An even one-for-one exchange gives 0, a plain sacrifice of a man -1.
int exchange_balance(const Position& c) {
    MoveList theirs;
    generate_captures(c, theirs);
    int balance = 12;
    for (const Move& x : theirs) {
        Position after = c;
        after.make_move(x);
        MoveList ours;
        generate_captures(after, ours);
        int back = 0;
        for (const Move& y : ours) back = std::max(back, popcount(y.captures));
        balance = std::min(balance, back - popcount(x.captures));
    }
    return balance;
}

bool is_promotion(const Position& pos, const Move& m) {
    return !(pos.kings() & bit(m.from)) && (bit(m.to) & promo_row(pos.side_to_move()));
}

// Conversion search (see Engine::go). Database wins without distance information are searched with a static value
// of +-(CONV_BASE + progress): above any normal evaluation, so the winner never trades the win for anything, and
// below SCORE_KNOWN_WIN, so they stay ordinary heuristic scores for the hash table and the pruning code.
constexpr Score CONV_BASE = 10000;
constexpr Score CONV_PROGRESS = 4000;  // bound on the progress term
constexpr int MTC_SCORE_CAP = 4000;    // keeps SCORE_DB_WIN - ply - mtc above SCORE_KNOWN_WIN
// A won position that occurred once before: still won (only the third occurrence is a draw), but worth less than
// any line that makes progress (CONV_BASE - CONV_PROGRESS) and more than any real draw.
constexpr Score CONV_REPEAT = 2000;

// Once the no-progress draw is within reach, what a position is worth depends on how many plies have passed without
// a capture or man move, so from this count on it is part of the hash-table key: an entry made at one count is not
// used at another. Below it the count is left out, so that transpositions through king moves still meet (a very
// deep search of a simple ending can reach the limit from there; that is accepted). The conversion search's eval
// falls with every such ply, so there the count is keyed in steps of sixteen from the start.
constexpr int REV_KEYED = 48;
constexpr Key rev_key(int reversible, bool conversion) {
    if (reversible < REV_KEYED) reversible = conversion ? reversible / 16 : 0;
    if (reversible == 0) return 0;
    Key z = Key(reversible) * 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 32)) * 0xD6E8FEB86659FD93ull;
    return z ^ (z >> 32);
}

// Correction history: the static eval's average error against the search, by a hash of part of the board.
constexpr int CORR_BITS = 14;
constexpr int CORR_GRAIN = 256;
constexpr int CORR_LIMIT = 64 * CORR_GRAIN;  // centi-men per table
constexpr std::size_t corr_index(std::uint64_t v) {
    return std::size_t((v * 0x9E3779B97F4A7C15ull) >> (64 - CORR_BITS));
}

// Lazy SMP: helper threads skip some depths so they search different parts of the tree.
constexpr int SKIP_SIZE[] = {1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4};
constexpr int SKIP_PHASE[] = {0, 1, 0, 1, 2, 3, 0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5, 6, 7};

}  // namespace

struct RootMove {
    Move move;
    Score score = -SCORE_INF;
    Score prev_score = -SCORE_INF;
    std::vector<Move> pv;
};

struct TimeControl {
    Clock::time_point start;
    std::int64_t soft_ms = 0;  // don't start a new iteration after this
    std::int64_t hard_ms = 0;  // abort the search at this point (0 = no limit)
    std::uint64_t node_limit = 0;
};

struct Worker {
    Worker(Engine& e, int id) : eng(e), tt(e.tt_), id(id) { clear(); }

    // Quiet leaves return before writing the transposition table. Reuse just their static evaluations.
    // The low 16 bits of the position key select a slot, so the other 48 bits and the score fit in one word.
    Score evaluate(const Position& pos, int ply) {
        static_assert(SCORE_KNOWN_WIN < (1 << 15));
        const Key key = pos.key();
        auto& slot = eval_cache[std::uint16_t(key)];
        if (slot && (slot >> 16) == (key >> 16)) return std::int16_t(slot);
        const Score value = net ? nn.evaluate(*net, pos, ply) : evaluator->linear(pos);
        slot = (key & ~Key(0xffff)) | std::uint16_t(value);
        return value;
    }
    Score conversion_eval(const Position& pos, bool winning) const;

    void clear() {
        clear_eval_cache();
        std::memset(history, 0, sizeof(history));
        std::memset(cont, 0, sizeof(cont));
        std::memset(follow, 0, sizeof(follow));
        std::memset(capture, 0, sizeof(capture));
        std::memset(killers, 0, sizeof(killers));
    }

    // Everything learned from the evaluator's output, stale once it is replaced.
    void clear_eval_cache() {
        std::memset(eval_cache, 0, sizeof(eval_cache));
        std::memset(corr, 0, sizeof(corr));
    }

    // Keys of the correction tables: our men, their men, and the kings with the number of men.
    std::array<std::size_t, 3> corr_slots(const Position& pos) const {
        const Color us = pos.side_to_move();
        const Bitboard own = pos.men(us), opp = pos.men(~us);
        const std::uint64_t kings = std::uint64_t(pos.kings(us)) << 32 | pos.kings(~us);
        const std::uint64_t men = std::uint64_t(popcount(own)) << 5 | popcount(opp);
        return {corr_index(own), corr_index(opp), corr_index(kings ^ men * 0xD6E8FEB86659FD93ull)};
    }
    // The static eval as the search uses it. The hash table keeps the raw value.
    Score adjusted_eval(const Position& pos, Score raw) const {
        int v = raw;
        if (P.corr_hist) {
            const auto slot = corr_slots(pos);
            const Color us = pos.side_to_move();
            int sum = 0;
            for (int t = 0; t < 3; ++t) sum += corr[t][us][slot[t]];
            v += sum * P.corr_hist / (300 * CORR_GRAIN);
        }
        if (P.rev_scale) v -= v * pos.reversible_plies() * P.rev_scale / (100 * NO_PROGRESS_PLIES);
        return std::clamp(v, -SCORE_KNOWN_WIN + 1, SCORE_KNOWN_WIN - 1);
    }
    // Moves each table towards the search's result minus the raw eval, faster the deeper the search.
    void update_correction(const Position& pos, int error, int depth) {
        const auto slot = corr_slots(pos);
        const Color us = pos.side_to_move();
        const int w = std::min(depth + 1, 16);
        for (int t = 0; t < 3; ++t) {
            std::int16_t& c = corr[t][us][slot[t]];
            c = std::int16_t(std::clamp((c * (256 - w) + error * CORR_GRAIN * w) / 256, -CORR_LIMIT, CORR_LIMIT));
        }
    }

    // A draw at this ply, from the side to move there. The root side moves at even plies.
    Score draw_score(int ply) const {
        if (!P.contempt || conversion) return SCORE_DRAW;
        return ply & 1 ? P.contempt : -P.contempt;
    }
    // Hash-table key of a position after `reversible` plies without progress. With contempt, scores depend on
    // which side is at the root.
    Key node_key(Key key, int reversible) const { return key ^ rev_key(reversible, conversion) ^ root_salt; }

    void update_pv(int ply, const Move& m) {
        pv[ply][ply] = m;
        for (int k = ply + 1; k < pv_len[ply + 1]; ++k) pv[ply][k] = pv[ply + 1][k];
        pv_len[ply] = std::max(pv_len[ply + 1], ply + 1);
    }

    void setup(const Position& root, const std::vector<Key>& game_keys, const std::vector<Move>& root_moves);
    void iterate(const Limits& limits, TimeControl& tc, const Engine::InfoFn* on_info);
    Score search(Position& pos, Score alpha, Score beta, int depth, int ply, bool cut_node, int qext);

    bool stopped() const { return eng.stop_.load(std::memory_order_relaxed); }
    void check_limits();
    bool is_repetition(const Position& pos, int ply) const;
    int occurrences(const Position& pos, int ply) const;
    bool repeats(Key key, int ply, int reversible) const;
    void update_quiet_stats(Color us, const Move& best, const Move* tried, int ntried, int depth, int ply);
    int quiet_score(Color us, const Move& m, int ply) const {
        const int base = history[us][m.from][m.to] +
                         (P.cont_hist ? cont[prev_to[ply]][m.from][m.to] * P.cont_weight / 100 : 0);
        if (!P.follow_hist || ply < 2) return base;
        return base + follow[us][prev_to[ply - 1]][m.from][m.to] * P.follow_hist / 100;
    }
    SearchInfo make_info(int depth, Score score) const;

    Engine& eng;
    TranspositionTable& tt;
    const int id;
    SearchParams P;
    TimeControl* tc = nullptr;
    const Evaluator* evaluator = nullptr;
    const nnue::Network* net = nullptr;  // the evaluator's network, if it has one
    nnue::AccumulatorStack nn;
    std::uint64_t eval_cache[1 << 16];
    std::int16_t corr[3][2][1 << CORR_BITS];  // [our men, their men, kings and counts][side to move][hash]
    Key root_salt = 0;

    Position root;
    std::vector<RootMove> roots;
    std::vector<Key> keys;  // game history keys followed by the current search path
    std::size_t hist_len = 0;

    std::int16_t history[2][32][32];
    std::int16_t cont[33][32][32];  // [destination of the opponent's last move (32 = none)][from][to]
    std::int16_t follow[2][32][32][32];
    std::int16_t capture[2][32][32];
    Move killers[MAX_PLY + 8][2];
    int prev_to[MAX_PLY + 8];  // destination of the move that led to each ply (32 at the root)
    Score evals[MAX_PLY + 8];    // static eval at each ply of the current line, SCORE_INF if there is none
    int doubled[MAX_PLY + 8] = {};  // double extensions on the current line
    Move excluded[MAX_PLY + 8];  // move skipped by a singular-extension verification search at this ply
    bool has_excluded[MAX_PLY + 8] = {};
    Move pv[MAX_PLY + 8][MAX_PLY + 8];
    int pv_len[MAX_PLY + 8];

    std::atomic<std::uint64_t> nodes{0};
    std::atomic<std::uint64_t> tbhits{0};
    int egdb_pieces = 0;
    int conversion = 0;  // Engine::conversion_
    int mtc_pieces = 0;  // conversion search: database distances are used up to this many pieces
    int seldepth = 0;
    int root_depth = 0;
    int completed_depth = 0;
    Score completed_score = -SCORE_INF;  // score of the last completed iteration
    bool partial = false;                // the search stopped inside an iteration that had scored a root move
    bool root_restricted = false;        // the root list leaves out legal moves (searchmoves, avoid list)
};

void Worker::setup(const Position& r, const std::vector<Key>& game_keys, const std::vector<Move>& root_moves) {
    root = r;
    hist_len = game_keys.size();
    keys.assign(hist_len + MAX_PLY + 8, 0);
    std::copy(game_keys.begin(), game_keys.end(), keys.begin());
    roots.clear();
    for (const Move& m : root_moves) roots.push_back({m, -SCORE_INF, -SCORE_INF, {m}});
    MoveList all;
    generate_moves(r, all);
    root_restricted = roots.size() != all.size();
    completed_score = -SCORE_INF;
    partial = false;
    nodes = 0;
    tbhits = 0;
    egdb_pieces = eng.egdb_pieces_;
    conversion = eng.conversion_;
    mtc_pieces = std::min({eng.egdb_pieces_, egdb::max_mtc_pieces(), eng.egdb_mtc_pieces_});
    seldepth = 0;
    completed_depth = 0;
    P = eng.params;
    root_salt = P.contempt && r.side_to_move() == BLACK ? 0xA0761D6478BD642Full : 0;
    evaluator = eng.eval_.get();
    net = evaluator->network();
    if (net) nn.reset(*net, root);
}

// The winner's progress: material, men advanced towards the king row, fewer pieces on the board, the winner's kings
// close to the loser's pieces, the loser short of moves, and plies left before the no-progress draw (a capture or
// man move resets them), counted ever more steeply as the limit nears.
Score Worker::conversion_eval(const Position& pos, bool winning) const {
    const Color w = winning ? pos.side_to_move() : ~pos.side_to_move();
    auto side = [&](Color c) {
        int v = 300 * popcount(pos.men(c)) + 400 * popcount(pos.kings(c));
        for (Bitboard m = pos.men(c); m;) v += 15 * advance_of(c, pop_lsb(m));
        return v;
    };
    // King moves between two squares: the larger of the row and the column distance.
    auto col = [](int sq) { return 2 * (sq & 3) + (row_of(sq) & 1); };
    int distance = 0;  // from each of the winner's kings to the nearest piece of the loser
    for (Bitboard k = pos.kings(w); k;) {
        const int a = pop_lsb(k);
        int nearest = 7;
        for (Bitboard o = pos.pieces(~w); o;) {
            const int b = pop_lsb(o);
            nearest = std::min(nearest, std::max(std::abs(row_of(a) - row_of(b)), std::abs(col(a) - col(b))));
        }
        distance += nearest;
    }
    const int r = pos.reversible_plies();
    const int late = std::max(0, r - 50);
    const Score progress = std::clamp(side(w) - side(~w) - 50 * pos.piece_count() - 40 * distance -
                                          10 * quiet_move_count(pos, ~w) - 4 * r - 3 * late * late,
                                      -CONV_PROGRESS, CONV_PROGRESS);
    return winning ? CONV_BASE + progress : -CONV_BASE - progress;
}

bool Worker::is_repetition(const Position& pos, int ply) const {
    return repeats(pos.key(), ply, pos.reversible_plies());
}

// How often the position already occurred in the game or on the current search path.
int Worker::occurrences(const Position& pos, int ply) const {
    const long idx = long(hist_len) + ply;
    const long stop = std::max(0L, idx - pos.reversible_plies());
    int n = 0;
    for (long i = idx - 2; i >= stop; i -= 2) n += keys[i] == pos.key();
    return n;
}

// True if the position with this key, reached at `ply` after `reversible` plies without a capture or man move,
// already occurred in the game or on the current search path.
bool Worker::repeats(Key key, int ply, int reversible) const {
    const long idx = long(hist_len) + ply;
    const long stop = std::max(0L, idx - reversible);
    for (long i = idx - 2; i >= stop; i -= 2)
        if (keys[i] == key) return true;
    return false;
}

void Worker::check_limits() {
    if (eng.stop_poll_ && eng.stop_poll_()) eng.stop();
    if (!tc) return;
    if (tc->hard_ms && elapsed_ms(tc->start) >= tc->hard_ms) eng.stop();
    if (tc->node_limit && nodes.load(std::memory_order_relaxed) * eng.threads_ >= tc->node_limit) eng.stop();
}

// Moves a history value towards +-16384. A larger step would overshoot that bound.
static void adjust_history(std::int16_t& value, int bonus) {
    bonus = std::clamp(bonus, -16384, 16384);
    value = std::int16_t(value + bonus - value * std::abs(bonus) / 16384);
}

void Worker::update_quiet_stats(Color us, const Move& best, const Move* tried, int ntried, int depth, int ply) {
    const int bonus = std::min(depth * depth * P.hist_bonus, P.hist_max);
    auto adjust = [&](const Move& m, int b) {
        adjust_history(history[us][m.from][m.to], b);
        adjust_history(cont[prev_to[ply]][m.from][m.to], b);
        if (P.follow_hist && ply >= 2) adjust_history(follow[us][prev_to[ply - 1]][m.from][m.to], b);
    };
    adjust(best, bonus);
    for (int i = 0; i < ntried; ++i) adjust(tried[i], -bonus * P.hist_malus / 100);
    if (killers[ply][0] != best) {
        killers[ply][1] = killers[ply][0];
        killers[ply][0] = best;
    }
}

Score Worker::search(Position& pos, Score alpha, Score beta, int depth, int ply, bool cut_node, int qext) {
    const bool pv_node = beta - alpha > 1;
    const bool is_root = ply == 0;
    const Color us = pos.side_to_move();
    int conv = is_root ? conversion : 0;  // conversion search: this node is a database win (+1) or loss (-1)

    // Each counter has a single writer (its worker), so a plain increment is enough; others only read it.
    const std::uint64_t n = nodes.load(std::memory_order_relaxed);
    nodes.store(n + 1, std::memory_order_relaxed);
    if ((n & 1023) == 0 && id == 0) check_limits();
    if (stopped()) return 0;
    pv_len[ply] = ply;
    seldepth = std::max(seldepth, ply);
    keys[hist_len + ply] = pos.key();

    if (!is_root) {
        // The no-progress limit ends the game as a draw, unless the side to move has no move left: then the
        // move that got here won (the referee looks for that first).
        const bool limit = pos.reversible_plies() >= NO_PROGRESS_PLIES && (has_capture(pos, us) || quiet_targets(pos, us));
        if (!conversion) {
            if (limit || is_repetition(pos, ply)) return draw_score(ply);
        } else if (const int seen = limit ? 2 : occurrences(pos, ply)) {
            // Conversion search: as for the referee, only the third occurrence of a position is a draw. A won
            // position seen once before scores CONV_REPEAT, so that when every winning move repeats a position they
            // still rank above the moves that give the win away.
            if (seen >= 2) return SCORE_DRAW;
            const egdb::Wld r = game_value(pos);
            return r == egdb::Wld::Win ? CONV_REPEAT : r == egdb::Wld::Loss ? -CONV_REPEAT : SCORE_DRAW;
        }
        // Mate distance pruning.
        alpha = std::max(alpha, -SCORE_WIN + ply);
        beta = std::min(beta, SCORE_WIN - ply - 1);
        if (alpha >= beta) return alpha;
        if (ply >= MAX_PLY - 2 && !conversion) return evaluate(pos, ply);

        // Endgame database: exact result. Wins prefer the shortest path into the database.
        if (pos.piece_count() <= egdb_pieces) {
            const egdb::Wld r = game_value(pos);
            if (r != egdb::Wld::Unknown) {
                tbhits.store(tbhits.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
                if (!conversion || r == egdb::Wld::Draw)
                    return r == egdb::Wld::Draw ? draw_score(ply)
                           : r == egdb::Wld::Win ? SCORE_DB_WIN - ply
                                                 : -SCORE_DB_WIN + ply;
                // Conversion search: with a distance the winner takes the fastest conversion and the loser the
                // slowest; without one the position is searched on with the conversion eval.
                if (pos.piece_count() <= mtc_pieces) {
                    const int mtc = std::min(conversion_plies(pos), MTC_SCORE_CAP);
                    if (mtc >= 0) return r == egdb::Wld::Win ? SCORE_DB_WIN - ply - mtc : -SCORE_DB_WIN + ply + mtc;
                }
                conv = r == egdb::Wld::Win ? 1 : -1;
            }
        }
        if (ply >= MAX_PLY - 2) return conv ? conversion_eval(pos, conv > 0) : evaluate(pos, ply);
    }

    const bool excluding = has_excluded[ply];
    TTData tte;
    const Key tt_key = node_key(pos.key(), pos.reversible_plies());
    const bool tt_hit = !excluding && tt.probe(tt_key, tte);
    const Score tt_score = tt_hit ? score_from_tt(tte.score, ply) : 0;
    if (!pv_node && tt_hit && tte.depth >= depth &&
        (tte.bound & (tt_score >= beta ? BOUND_LOWER : BOUND_UPPER))) {
        if (P.tt_hist && tt_score >= beta && tte.move.valid() && depth >= 2 && !conversion &&
            std::abs(row_of(tte.move.from()) - row_of(tte.move.to())) == 1) {
            // A capture always changes rows by an even number.
            const Move m{std::uint8_t(tte.move.from()), std::uint8_t(tte.move.to()), 0};
            if (!is_promotion(pos, m)) update_quiet_stats(us, m, nullptr, 0, depth, ply);
        }
        return tt_score;
    }

    // At the horizon only captures are searched, so quiet moves are generated only if the search goes on.
    MoveList moves;
    if (is_root)
        for (const RootMove& rm : roots) moves.push(rm.move);
    else if (depth > 0)
        generate_moves(pos, moves);
    else
        generate_captures(pos, moves);
    if (moves.empty() && (depth > 0 || !quiet_targets(pos, us))) return -SCORE_WIN + ply;

    // With a capture forced, nothing below uses the static eval (no pruning applies), so skip computing it.
    const bool forced_capture = !moves.empty() && moves[0].is_capture();
    const Score raw_eval = tt_hit           ? Score(tte.eval)
                           : forced_capture ? 0
                           : conv           ? conversion_eval(pos, conv > 0)
                                            : evaluate(pos, ply);
    const bool has_eval = !forced_capture && !conversion;
    const Score eval = has_eval ? adjusted_eval(pos, raw_eval) : raw_eval;
    evals[ply] = has_eval ? eval : SCORE_INF;

    if (depth <= 0 && !forced_capture) {
        // Horizon. If the opponent threatens a capture the static eval can't be trusted: look one ply further.
        if (qext > 0 && has_capture(pos, ~us)) {
            --qext;
            depth = 1;
            generate_moves(pos, moves);
        } else {
            return eval;
        }
    }

    // Whether the eval rose since our last turn (or the one before, if a capture was forced on us there). Neither
    // flag is set without an earlier eval to compare with.
    bool better = false, worse = false;
    if (has_eval)
        for (int p = ply - 2; p >= 0 && p >= ply - 4; p -= 2)
            if (evals[p] != SCORE_INF) {
                better = eval > evals[p];
                worse = !better;
                break;
            }
    // The estimate the pruning rules use.
    const Score estimate = P.tt_eval && has_eval && tt_hit && !is_decisive(tt_score) &&
                                   (tte.bound & (tt_score > eval ? BOUND_LOWER : BOUND_UPPER))
                               ? tt_score
                               : eval;

    // With the no-progress draw inside the remaining search the static eval says little about the outcome, so the
    // pruning rules that rely on it, and the shortcuts that rely on a shallower search (ProbCut, the singular
    // verification), stand down. Extensions can add a ply at every node below, hence twice the depth.
    const bool limit_near = pos.reversible_plies() + 2 * std::max(depth, 1) + 2 >= NO_PROGRESS_PLIES;

    // Razoring: far below alpha at low depth, check whether the horizon search agrees.
    if (!pv_node && !excluding && !forced_capture && !conversion && !limit_near && depth > 0 &&
        depth <= P.razor_depth &&
        estimate + P.razor_margin * depth < alpha && !is_decisive(alpha)) {
        const Score s = search(pos, alpha - 1, alpha, 0, ply, cut_node, qext);
        if (stopped()) return 0;
        if (s < alpha) return s;
        pv_len[ply] = ply;
    }

    // Reverse futility pruning: far above beta at low depth, assume a quiet move holds it.
    if (!pv_node && !excluding && !forced_capture && !conversion && !limit_near && depth > 0 &&
        depth <= P.rfp_max_depth && !is_decisive(beta) &&
        estimate - std::max(0, P.rfp_margin * depth - (better ? P.rfp_better : 0)) >= beta && !has_capture(pos, ~us))
        return estimate;

    // Internal iterative reduction: no hash move at high depth means this node is probably unimportant.
    if (depth >= P.iir_depth && !(tt_hit && tte.move.valid())) --depth;

    // Enhanced transposition cutoff: a child already known to refute this node from the hash table.
    if (!is_root && !excluding && depth >= P.etc_min_depth) {
        for (const Move& m : moves) {
            TTData ce;
            const Key ck = pos.key_after(m);
            const int reversible = (pos.kings() & bit(m.from)) && !m.is_capture() ? pos.reversible_plies() + 1 : 0;
            if (!tt.probe(node_key(ck, reversible), ce) || ce.depth < depth - 1 ||
                !(ce.bound & BOUND_UPPER))
                continue;
            const Score cs = -score_from_tt(ce.score, ply + 1);
            if (cs < beta || is_decisive(cs)) continue;
            // The child's own search would call a repetition or the no-progress limit a draw before it looked at
            // the hash table, so its entry says nothing about this line.
            if (reversible && (reversible >= NO_PROGRESS_PLIES || repeats(ck, ply + 1, reversible))) continue;
            return cs;
        }
    }

    // ProbCut: if a shallower search clears beta by a margin, the full-depth search very likely clears beta.
    if (!pv_node && !excluding && !forced_capture && !conversion && !limit_near && depth >= P.probcut_depth &&
        !is_decisive(beta)) {
        const Score pb = beta + P.probcut_margin;
        const Score s = search(pos, pb - 1, pb, depth - P.probcut_reduction, ply, cut_node, qext);
        if (stopped()) return 0;
        if (s >= pb) return s;
        pv_len[ply] = ply;
    }

    const int ext = depth > 0 && moves.size() == 1 && P.single_reply_ext ? 1 : 0;
    const bool first_cut = P.alternate_cut && !pv_node && !cut_node && !conversion;

    // A single move has no ordering or alternative to verify. It is always searched at full
    // depth, including the usual extension above the horizon.
    if (moves.size() == 1 && !is_root && !excluding) {
        const Move m = moves[0];
        Position child = pos;
        child.make_move(m);
        tt.prefetch(node_key(child.key(), child.reversible_plies()));
        if (net) nn.push(ply + 1, pos, m);
        prev_to[ply + 1] = m.to;
        doubled[ply + 1] = doubled[ply];
        const Score s = -search(child, -beta, -alpha, depth - 1 + ext, ply + 1, first_cut, qext);
        if (stopped()) return 0;
        if (s > alpha) update_pv(ply, m);
        if (s >= beta && !forced_capture && !is_promotion(pos, m))
            update_quiet_stats(us, m, nullptr, 0, depth, ply);
        const Bound bound = s >= beta ? BOUND_LOWER : s > alpha ? BOUND_EXACT : BOUND_UPPER;
        tt.store(tt_key, score_to_tt(s, ply), raw_eval, std::max(depth, -8), bound,
                 s > alpha ? TTMove::make(m.from, m.to, 0) : TTMove{});
        return s;
    }

    // Singular extension: if every alternative to the hash move fails well below its score, the hash move is
    // forced in all but name and gets one extra ply. If an alternative also beats beta, cut (multi-cut).
    int tt_move_ext = 0;
    // Not with the no-progress draw inside the remaining search: the reduced verification search stops short of it.
    if (!is_root && !excluding && !limit_near && depth >= P.se_depth && tt_hit && tte.move.valid() &&
        (tte.bound & BOUND_LOWER) && tte.depth >= depth - P.se_tt_depth && !is_decisive(tt_score) && moves.size() > 1) {
        const int tt_i = find_move(moves, tte.move);
        if (tt_i >= 0) {
            const Score sb = tt_score - P.se_margin * depth / 8;
            excluded[ply] = moves[tt_i];
            has_excluded[ply] = true;
            // At depth 0 the static eval would stand in for the alternatives.
            const int reduced = std::max(1, (depth - 1) * P.se_reduction / 100);
            const Score s = search(pos, sb - 1, sb, reduced, ply, cut_node, qext);
            has_excluded[ply] = false;
            if (stopped()) return 0;
            pv_len[ply] = ply;
            if (s < sb)
                tt_move_ext = P.se_double && !pv_node && s < sb - P.se_double && doubled[ply] < 3 ? 2 : 1;
            else if (sb >= beta)
                return sb;
            else if (P.se_neg && tt_score >= beta)
                tt_move_ext = -1;
        }
    }

    // What a quiet move's offer to the opponent comes to, worked out when first needed.
    constexpr int NOT_KNOWN = 100, NO_OFFER = 99;
    const bool exchanges = !forced_capture && (P.exch_order || P.exch_depth || P.lmr_loss);
    int balance[MoveList::CAPACITY];
    if (exchanges) std::fill_n(balance, moves.size(), NOT_KNOWN);
    auto balance_of = [&](std::size_t i) {
        if (balance[i] == NOT_KNOWN) {
            Position c = pos;
            c.make_move(moves[i]);
            balance[i] = has_capture(c, ~us) ? exchange_balance(c) : NO_OFFER;
        }
        return balance[i];
    };

    // Move ordering.
    int order[MoveList::CAPACITY];
    const int tt_idx = is_root ? 0 : find_move(moves, tt_hit ? tte.move : TTMove{});
    for (std::size_t i = 0; i < moves.size(); ++i) {
        const Move& m = moves[i];
        int s;
        if (is_root)
            s = -int(i);  // keep the order from the previous iteration
        else if (int(i) == tt_idx)
            s = 1 << 30;
        else if (m.is_capture())
            s = (1 << 24) + 1024 * popcount(m.captures) + 256 * popcount(m.captures & pos.kings()) +
                (P.capture_hist ? capture[us][m.from][m.to] : 0);
        else if (is_promotion(pos, m))
            s = 1 << 23;
        else if (m == killers[ply][0])
            s = (1 << 22) + 1;
        else if (m == killers[ply][1])
            s = 1 << 22;
        else
            s = quiet_score(us, m, ply);
        if (P.exch_order && !is_root && !forced_capture && s < (1 << 23)) {
            const int b = balance_of(i);
            if (b != NO_OFFER && b > 0)
                s = (1 << 22) + 1 + b;  // wins material at once: before the killers
            else if (b < 0 && s < (1 << 22))
                s += b * P.exch_order;
        }
        order[i] = s;
    }

    Score best = -SCORE_INF;
    int best_idx = -1;
    MoveList quiets;  // quiet moves searched without a cutoff

    for (std::size_t n = 0; n < moves.size(); ++n) {
        // Selection sort: bring the best-ordered remaining move to position n.
        std::size_t bi = n;
        for (std::size_t j = n + 1; j < moves.size(); ++j)
            if (order[j] > order[bi]) bi = j;
        std::swap(moves[n], moves[bi]);
        std::swap(order[n], order[bi]);
        if (exchanges) std::swap(balance[n], balance[bi]);
        const Move m = moves[n];
        if (excluding && m == excluded[ply]) continue;
        const bool quiet = !m.is_capture() && !is_promotion(pos, m);

        // Shallow pruning of late quiet moves.
        if (!pv_node && quiet && n > 0 && best > -SCORE_KNOWN_WIN) {
            // Not in the conversion search: the one move that keeps a win can come late in the list.
            const int late = (P.lmp_base + depth * depth * P.lmp_slope / 100) * (worse ? P.lmp_worse : 100) / 100;
            if (depth <= P.lmp_depth && !conversion && int(quiets.size()) >= late) continue;
            if (depth <= P.fut_depth && !conversion && !limit_near &&
                estimate + P.fut_base + P.fut_margin * depth <= alpha)
                continue;
            if (P.hist_prune && depth <= P.hist_prune_depth && !conversion &&
                quiet_score(us, m, ply) < -P.hist_prune * depth)
                continue;
            if (P.exch_depth && depth <= P.exch_depth && has_eval && !limit_near) {
                const int b = balance_of(n);
                if (b < 0 && estimate + P.exch_margin * depth + 100 * b <= alpha) continue;
            }
        }

        Position child = pos;
        child.make_move(m);
        tt.prefetch(node_key(child.key(), child.reversible_plies()));
        if (net) nn.push(ply + 1, pos, m);
        const int move_ext = order[n] == (1 << 30) ? tt_move_ext : 0;
        const int new_depth = depth - 1 + ext + move_ext;
        prev_to[ply + 1] = m.to;
        doubled[ply + 1] = doubled[ply] + (move_ext > 1);

        Score s;
        if (n == 0) {
            s = -search(child, -beta, -alpha, new_depth, ply + 1, first_cut, qext);
        } else {
            int r = 0;
            if (depth >= P.lmr_min_depth && quiet) {
                r = eng.lmr_[std::min(depth, 63)][std::min<int>(int(n), 63)];
                const int hist = quiet_score(us, m, ply);
                if (P.lmr_fine) {
                    r += P.lmr_round - hist * P.lmr_hist / 6000;
                    if (cut_node) r += P.lmr_cut;
                    if (pv_node) r -= P.lmr_pv;
                    if (worse) r += P.lmr_worse;
                    if (P.lmr_threat && has_capture(pos, ~us)) r -= P.lmr_threat;
                    if (P.lmr_offer && has_capture(child, ~us)) r += P.lmr_offer;
                    if (P.lmr_loss && balance_of(n) < 0) r += P.lmr_loss;
                    r /= 100;
                } else {
                    r += cut_node - pv_node - hist / 6000;
                }
                r = std::clamp(r, 0, std::max(0, new_depth - 1));
            }
            s = -search(child, -alpha - 1, -alpha, new_depth - r, ply + 1, true, qext);
            if (s > alpha && r > 0) {
                // The reduced score says how much the full search still has to settle.
                int full = new_depth;
                if (P.lmr_deeper && s > best + P.lmr_deeper) ++full;
                else if (P.lmr_shallower && s < best + P.lmr_shallower) --full;
                if (full > new_depth - r) s = -search(child, -alpha - 1, -alpha, full, ply + 1, !cut_node, qext);
            }
            if (s > alpha && s < beta) s = -search(child, -beta, -alpha, new_depth, ply + 1, false, qext);
        }
        if (stopped()) return 0;

        if (is_root) {
            RootMove& rm = *std::find_if(roots.begin(), roots.end(), [&](const RootMove& r) { return r.move == m; });
            if (n == 0 || s > alpha) {
                rm.score = s;
                rm.pv.assign(1, m);
                rm.pv.insert(rm.pv.end(), pv[ply + 1] + ply + 1, pv[ply + 1] + pv_len[ply + 1]);
            } else {
                rm.score = -SCORE_INF;
            }
        }

        if (s > best) {
            best = s;
            if (s > alpha) {
                best_idx = int(n);
                update_pv(ply, m);
                if (s >= beta) {
                    if (quiet) update_quiet_stats(us, m, quiets.begin(), int(quiets.size()), depth, ply);
                    if (P.capture_hist && forced_capture && !excluding && moves.size() > 1) {
                        const int bonus = std::min(4000, std::max(depth, 1) * std::max(depth, 1) * 12 + 24);
                        adjust_history(capture[us][m.from][m.to], bonus);
                        for (std::size_t j = 0; j < n; ++j)
                            adjust_history(capture[us][moves[j].from][moves[j].to], -bonus);
                    }
                    break;
                }
                alpha = s;
            }
        }
        if (quiet) quiets.push(m);
    }

    if (excluding) return best == -SCORE_INF ? alpha : best;  // verification search: don't store
    Bound bound = best >= beta ? BOUND_LOWER : best_idx >= 0 ? BOUND_EXACT : BOUND_UPPER;
    TTMove tt_move = best_idx >= 0 ? encode_move(moves, std::size_t(best_idx)) : TTMove{};
    if (is_root && root_restricted) {
        // Only some of the legal moves were searched: their best score is a lower bound for the position and
        // nothing more, and the move reference has to be counted among all legal moves.
        if (best_idx < 0) return best;
        bound = BOUND_LOWER;
        MoveList all;
        generate_moves(pos, all);
        tt_move = encode_move(all, std::size_t(std::find(all.begin(), all.end(), moves[best_idx]) - all.begin()));
    }
    // A bound on the wrong side of the eval says nothing about its error.
    if (P.corr_hist && has_eval && depth > 0 && !is_decisive(best) &&
        !(bound == BOUND_LOWER && best <= eval) && !(bound == BOUND_UPPER && best >= eval))
        update_correction(pos, best - raw_eval, depth);
    tt.store(tt_key, score_to_tt(best, ply), raw_eval, std::max(depth, -8), bound, tt_move);
    return best;
}

SearchInfo Worker::make_info(int depth, Score score) const {
    SearchInfo info;
    info.depth = depth;
    info.seldepth = seldepth;
    info.score = score;
    for (const auto& w : eng.workers_) {
        info.nodes += w->nodes.load(std::memory_order_relaxed);
        info.tbhits += w->tbhits.load(std::memory_order_relaxed);
    }
    info.time_ms = elapsed_ms(tc->start);
    info.hashfull = tt.hashfull();
    info.pv = roots[0].pv;
    return info;
}

void Worker::iterate(const Limits& limits, TimeControl& t, const Engine::InfoFn* on_info) {
    tc = &t;
    const bool main = id == 0;
    Move last_best = roots[0].move;
    int stability = 0;
    Score last_score = SCORE_INF;  // score of the previous completed iteration (main thread)

    prev_to[0] = 32;
    for (root_depth = 1; root_depth <= limits.depth; ++root_depth) {
        if (!main && id < 20 && ((root_depth + SKIP_PHASE[id]) / SKIP_SIZE[id]) % 2) continue;

        for (RootMove& rm : roots) {
            rm.prev_score = rm.score;
            rm.score = -SCORE_INF;
        }
        seldepth = 0;

        Score prev = roots[0].prev_score;
        Score delta = P.aspiration_delta;
        Score alpha = -SCORE_INF, beta = SCORE_INF;
        if (root_depth >= 4 && !is_decisive(prev)) {
            alpha = std::max(prev - delta, -SCORE_INF);
            beta = std::min(prev + delta, SCORE_INF);
        }

        Score score;
        while (true) {
            score = search(root, alpha, beta, root_depth, 0, false, P.threat_qext);
            std::stable_sort(roots.begin(), roots.end(),
                             [](const RootMove& a, const RootMove& b) { return a.score > b.score; });
            if (stopped()) break;
            if (score <= alpha) {
                beta = (alpha + beta) / 2;
                alpha = std::max(score - delta, -SCORE_INF);
            } else if (score >= beta) {
                beta = std::min(score + delta, SCORE_INF);
            } else {
                break;
            }
            delta += delta / 2 + 5;
        }
        if (stopped()) {
            partial = roots[0].score != -SCORE_INF;  // the result uses a score from this unfinished iteration
            break;
        }
        completed_depth = root_depth;
        completed_score = score;

        if (!main) continue;
        if (on_info && *on_info) (*on_info)(make_info(root_depth, score));

        if (roots[0].move == last_best)
            ++stability;
        else
            stability = 0;
        last_best = roots[0].move;
        const bool dropping = P.tm_drop > 0 && last_score != SCORE_INF && !is_decisive(score) &&
                              score < last_score - P.tm_drop;
        last_score = score;

        if (limits.infinite) continue;
        if (roots.size() == 1 && (t.soft_ms || t.hard_ms) && limits.searchmoves.empty()) break;
        if (t.soft_ms) {
            // A stable best move lets us stop early; a fresh change of mind buys extra time.
            double factor = stability >= 6 ? 0.5 : stability >= 3 ? 0.8 : stability == 0 ? 1.6 : 1.0;
            if (dropping) factor = std::max(factor, 1.0) * P.tm_drop_factor / 100.0;  // a falling score: think longer
            if (limits.movetime_ms) factor = 1.0;  // a fixed time per move: nothing is saved by stopping early
            if (elapsed_ms(t.start) > std::int64_t(t.soft_ms * factor)) break;
        }
        if (is_decisive(score) && SCORE_WIN - std::abs(score) < root_depth && std::abs(score) > SCORE_MATE_BOUND)
            break;  // found a forced win/loss shorter than the search depth
    }
    if (main) eng.stop();
}

// The parameter called `name`, or nullptr.
static int SearchParams::* parameter(const std::string& name) {
    struct Entry {
        const char* name;
        int SearchParams::* field;
    };
#define P(field) Entry{#field, &SearchParams::field}
    static constexpr Entry table[] = {
        P(aspiration_delta),
        P(rfp_margin),
        P(rfp_max_depth),
        P(rfp_better),
        P(lmr_base),
        P(lmr_mult),
        P(lmr_min_depth),
        P(lmr_fine),
        P(lmr_round),
        P(lmr_hist),
        P(lmr_cut),
        P(lmr_pv),
        P(lmr_worse),
        P(lmr_threat),
        P(lmr_offer),
        P(lmr_loss),
        P(lmr_deeper),
        P(lmr_shallower),
        P(threat_qext),
        P(single_reply_ext),
        P(etc_min_depth),
        P(probcut_depth),
        P(probcut_margin),
        P(probcut_reduction),
        P(lmp_depth),
        P(lmp_base),
        P(lmp_slope),
        P(lmp_worse),
        P(fut_depth),
        P(fut_margin),
        P(fut_base),
        P(hist_prune),
        P(hist_prune_depth),
        P(exch_order),
        P(exch_depth),
        P(exch_margin),
        P(cont_hist),
        P(cont_weight),
        P(hist_bonus),
        P(hist_max),
        P(hist_malus),
        P(iir_depth),
        P(follow_hist),
        P(capture_hist),
        P(tt_hist),
        P(alternate_cut),
        P(corr_hist),
        P(rev_scale),
        P(tt_eval),
        P(se_depth),
        P(se_margin),
        P(se_tt_depth),
        P(se_reduction),
        P(se_double),
        P(se_neg),
        P(razor_depth),
        P(razor_margin),
        P(contempt),
        P(tm_soft),
        P(tm_hard),
        P(tm_drop),
        P(tm_drop_factor),
        P(tm_open_pieces),
        P(tm_open_factor),
    };
#undef P
    for (const Entry& e : table)
        if (name == e.name) return e.field;
    return nullptr;
}

bool SearchParams::set(const std::string& name, int value) {
    const auto field = parameter(name);
    if (field) this->*field = value;
    return field != nullptr;
}

std::optional<int> SearchParams::get(const std::string& name) const {
    const auto field = parameter(name);
    return field ? std::optional<int>(this->*field) : std::nullopt;
}

bool SearchParams::set_all(const std::string& spec) {
    bool ok = true;
    std::size_t pos = 0;
    while (pos < spec.size()) {
        std::size_t end = spec.find(',', pos);
        if (end == std::string::npos) end = spec.size();
        const std::string item = spec.substr(pos, end - pos);
        const std::size_t eq = item.find('=');
        if (eq == std::string::npos || !set(item.substr(0, eq), std::stoi(item.substr(eq + 1)))) ok = false;
        pos = end + 1;
    }
    return ok;
}

Engine::Engine() {
    tt_.resize(64);
    set_threads(1);
}

Engine::~Engine() = default;

// The new workers are built before the old ones go: if that fails, the engine keeps what it had.
void Engine::set_threads(int n) {
    n = std::max(1, n);
    std::vector<std::unique_ptr<Worker>> fresh;
    for (int i = 0; i < n; ++i) fresh.push_back(std::make_unique<Worker>(*this, i));
    workers_ = std::move(fresh);
    threads_ = n;
}

void Engine::set_hash_mb(std::size_t mb) { tt_.resize(mb); }

void Engine::set_evaluator(std::shared_ptr<const Evaluator> e) {
    eval_ = std::move(e);
    tt_.clear();
    for (auto& w : workers_) w->clear_eval_cache();
}

void Engine::new_game() {
    tt_.clear();
    for (auto& w : workers_) w->clear();
}

void Engine::set_position(const Position& root, const std::vector<Position>& history) {
    root_ = root;
    history_.clear();
    for (const Position& p : history) history_.push_back(p.key());
    // Count trailing reversible plies: consecutive positions whose men and piece counts are unchanged.
    int rev = 0;
    const Position* next = &root;
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        const bool reversible = it->men(BLACK) == next->men(BLACK) && it->men(WHITE) == next->men(WHITE) &&
                                it->piece_count() == next->piece_count();
        if (!reversible) break;
        ++rev;
        next = &*it;
    }
    root_.set_reversible_plies(rev);
    // A later visit to one of these boards would end the game. Keep the boards themselves so the
    // conversion proof can use their table distances to rule out irrelevant repetitions.
    twice_.clear();
    if (rev >= 4 && rev < NO_PROGRESS_PLIES) {
        for (auto it = history.end() - rev; it != history.end(); ++it)
            if (*it == root || std::find(it + 1, history.end(), *it) != history.end()) twice_.push_back(*it);
    }
}

// Database play when the root is in the MTC tables and decided. The winner keeps the WLD win: at MTC 0 it plays a
// winning capture or man move, otherwise it prefers any winning capture or man move and else steps to the winning
// king move with the smallest child MTC. The loser plays to the child with the largest MTC. Every man move counts
// as progress here (the tables count only advances of the leading man). Exclude any conversion that
// lets the opponent draw under the match clock, even when it resets that clock. A theoretical win
// that is drawn even with a fresh clock may still be played for a win, but cannot be claimed.
std::optional<std::pair<Move, Score>> Engine::egdb_root_move(const Position& root,
                                                             const std::vector<Move>& list) const {
    if (!egdb_pieces_ || root.piece_count() > std::min({egdb_pieces_, egdb::max_mtc_pieces(), egdb_mtc_pieces_}))
        return std::nullopt;
    auto theoretical = [](const Position& p) {
        return egdb::probe(p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move());
    };
    const egdb::Wld r = theoretical(root);
    if (r != egdb::Wld::Win && r != egdb::Wld::Loss) return std::nullopt;
    const int root_mtc = conversion_plies(root);
    const bool clock_draw = root_mtc == egdb::MTC_DRAW;
    if (root_mtc < 0 && !clock_draw) return std::nullopt;

    const bool winning = r == egdb::Wld::Win;
    std::optional<Move> best;
    int best_key = 0;
    int distance = root_mtc;
    for (const Move& m : list) {
        Position c = root;
        c.make_move(m);
        MoveList replies;
        generate_moves(c, replies);
        const bool converting = m.is_capture() || !(root.kings() & bit(m.from));
        if (winning) {
            // The child must be lost for the opponent: either no moves at all or a database loss.
            if (!replies.empty() && (clock_draw ? theoretical(c) : game_value(c)) != egdb::Wld::Loss) continue;
            // At MTC 0 play a converting move; otherwise step to a child one ply closer to conversion.
            const int cm = replies.empty() ? 0 : conversion_plies(c);
            const int key = root_mtc == 0 ? (converting ? 0 : 1000 + cm) : (converting ? -1 : cm);
            if (!best || key < best_key) {
                best = m;
                best_key = key;
                // A restriction (including the game history) can rule out every shortest route. A king move
                // still has to fit its own distance to conversion inside the no-progress window for a win claim.
                distance = converting || replies.empty() ? root_mtc : std::max(root_mtc, 1 + cm);
            }
        } else {
            const int cm = replies.empty() ? -1000 : conversion_plies(c);
            if (clock_draw && cm == egdb::MTC_DRAW) return std::pair{m, SCORE_DRAW};
            if (!best || cm > best_key) best = m, best_key = cm;
        }
    }
    if (!best) return std::nullopt;
    if (clock_draw) return std::pair{*best, SCORE_DRAW};
    return std::pair{*best, winning ? SCORE_DB_WIN - distance : -SCORE_DB_WIN + root_mtc};
}

// The game ends as a draw at p, as the referee counts it, unless the side to move there has no move (the caller
// checks that): p reaches the no-progress limit, or it is the third occurrence of the position. The positions it
// can repeat are the last rev of the game before it (`before`, oldest first; those with the other side to move never
// match).
static bool rule_draw(const Position& p, const std::vector<Key>& before) {
    const int rev = p.reversible_plies();
    if (rev >= NO_PROGRESS_PLIES) return true;
    const std::size_t window = std::min<std::size_t>(before.size(), std::size_t(rev));
    return std::count(before.end() - std::ptrdiff_t(window), before.end(), p.key()) >= 2;
}

// The game can end in a draw on our move, or the opponent can have a reply that draws. At either ply
// leaving the other side without a move takes precedence over the draw rules.
Engine::Draw Engine::draw_after(const Move& m, bool check_replies) const {
    if (!root_.reversible_plies()) return Draw::None;
    Position c = root_;
    c.make_move(m);
    if (!c.reversible_plies()) return Draw::None;
    MoveList replies;
    generate_moves(c, replies);
    if (replies.empty()) return Draw::None;
    std::vector<Key> before = history_;
    before.push_back(root_.key());
    if (rule_draw(c, before)) return Draw::Now;
    if (!check_replies) return Draw::None;
    before.push_back(c.key());
    for (const Move& reply : replies) {
        Position g = c;
        g.make_move(reply);
        if (!rule_draw(g, before)) continue;
        MoveList ours;
        generate_moves(g, ours);
        if (!ours.empty()) return Draw::OnReply;
    }
    return Draw::None;
}

// A claim is a statement about the game, which the scores do not see in full: the search does not look at its root's
// own rule draws, and a distance to a win says nothing about the no-progress count unless it is checked here.
Engine::Claim Engine::claim(const SearchResult& r) const {
    const bool win = !r.from_book && r.score >= SCORE_KNOWN_WIN;
    const Draw draw = draw_after(r.best, win);
    if (draw == Draw::Now) return Claim::Draw;
    if (!win || draw == Draw::OnReply) return Claim::None;
    // A WLD-only search may score a child without seeing how far the next
    // conversion is. Never let it override a draw known at the root.
    if (root_.piece_count() <= egdb_pieces_ && game_value(root_) == egdb::Wld::Draw) return Claim::None;
    // The root itself is already a draw: its third occurrence (the last rev positions before it are the ones it can
    // repeat), or the no-progress limit reached.
    const int rev = root_.reversible_plies();
    if (rule_draw(root_, history_)) return Claim::None;
    // The plies the game must go on before the win is in hand, each of which may be a king move (no progress); the
    // win is sure when none of them can reach the limit:
    // - a mate score is SCORE_WIN - d, d the plies up to and including the move that leaves the opponent without a
    //   move. That last move wins whatever the count says (the referee, draw_after), so only the d - 1 plies
    //   before it count: rev + d - 1 < NO_PROGRESS_PLIES;
    // - from a won root in the database (a conversion search: egdb_root_move, Worker::search) a database score is
    //   SCORE_DB_WIN - ply - mtc: ply plies to the table position, then mtc plies (egdb::probe_mtc) before the
    //   converting move, a capture or man move that starts the count again. All ply + mtc plies come before that
    //   move: rev + ply + mtc < NO_PROGRESS_PLIES. The same holds at a root in the WLD tables outside the MTC tables
    //   (7 or 8 pieces): its search scores table positions inside the MTC tables with their distance and the others
    //   with the conversion eval, below SCORE_KNOWN_WIN, so its database wins carry the distance too and the root
    //   gets this rule.
    if (r.score > SCORE_MATE_BOUND)
        return rev + (SCORE_WIN - r.score) - 1 < NO_PROGRESS_PLIES ? Claim::Win : Claim::None;
    if (r.score > SCORE_DB_WIN) return Claim::None;  // no such score comes from the search or the tables
    if (conversion_ > 0) return rev + (SCORE_DB_WIN - r.score) < NO_PROGRESS_PLIES ? Claim::Win : Claim::None;
    // Any other root (outside the database) reaches the tables in the search: a database win is SCORE_DB_WIN - ply,
    // ply the plies to the table position, without the distance to the conversion. The table's win is then taken as
    // every engine's database win claim is, not as a proof that the conversion comes before the no-progress limit,
    // and refused when the count already runs high: rev + ply < NO_PROGRESS_PLIES / 2 leaves at least half the
    // window after the table position.
    return rev + (SCORE_DB_WIN - r.score) < NO_PROGRESS_PLIES / 2 ? Claim::Win : Claim::None;
}

SearchResult Engine::go(const Limits& limits, InfoFn on_info) {
    stop_ = false;
    tt_.new_search();

    TimeControl tc;
    tc.start = Clock::now();
    tc.node_limit = limits.nodes;
    if (limits.movetime_ms) {
        tc.soft_ms = tc.hard_ms = limits.movetime_ms;
    } else if (limits.target_ms) {
        // Opening moves decide most lost games, while the endgame is largely database play: optionally spend more
        // of the banked time while the board is still full.
        const bool opening = params.tm_open_pieces > 0 && root_.piece_count() >= params.tm_open_pieces;
        const std::int64_t target = std::int64_t(limits.target_ms) * (opening ? params.tm_open_factor : 100) / 100;
        tc.soft_ms = std::max<std::int64_t>(1, target * params.tm_soft / 100);
        tc.hard_ms = std::max<std::int64_t>(1, target * params.tm_hard / 100);
    } else if (limits.time_ms) {
        const int mtg = limits.moves_to_go ? std::min(limits.moves_to_go, 40) : 32;
        const std::int64_t reserve = std::min<std::int64_t>(limits.time_ms / 10, 1000);
        const std::int64_t avail = std::max<std::int64_t>(1, limits.time_ms - reserve);
        const std::int64_t base = avail / mtg + limits.inc_ms * 3 / 4;
        tc.soft_ms = std::max<std::int64_t>(1, base * 6 / 10);
        tc.hard_ms = std::max<std::int64_t>(1, std::min<std::int64_t>(avail * 4 / 10, base * 3));
    }

    MoveList list;
    generate_moves(root_, list);
    SearchResult result;
    if (list.empty()) return result;
    std::vector<Move> root_moves(list.begin(), list.end());
    const bool analysis = !limits.searchmoves.empty();
    if (analysis) {
        std::vector<Move> chosen;
        for (const Move& m : root_moves)
            if (std::ranges::find(limits.searchmoves, m) != limits.searchmoves.end()) chosen.push_back(m);
        if (!chosen.empty()) root_moves = std::move(chosen);
    }

    // Conversion search: the root is a database win or loss that egdb_root_move does not play from distances (none
    // for this piece count, or not asked for). Distances are used where there are some, and the other won and lost
    // positions are searched on with a conversion eval (Worker::search) instead of being cut off as equal wins.
    conversion_ = 0;
    bool db_root = false;  // the database knows the root's value, a draw included
    if (egdb_pieces_ && root_.piece_count() <= egdb_pieces_) {
        const egdb::Wld r = game_value(root_);
        conversion_ = r == egdb::Wld::Win ? 1 : r == egdb::Wld::Loss ? -1 : 0;
        db_root = r != egdb::Wld::Unknown;
    }

    // Take an immediate draw from a loss. At a table win check the actual game when
    // the clock or a twice-seen board can invalidate an otherwise winning strategy.
    auto db = limits.infinite ? std::nullopt : egdb_root_move(root_, root_moves);
    const auto stop_proof = [&] {
        return stop_.load(std::memory_order_relaxed) || (stop_poll_ && stop_poll_()) ||
               (tc.hard_ms && elapsed_ms(tc.start) >= tc.hard_ms);
    };
    if (conversion_ < 0 && !limits.infinite) {
        const auto draw =
            std::ranges::find_if(root_moves, [&](const Move& m) { return draw_after(m, false) == Draw::Now; });
        if (draw != root_moves.end()) {
            db = std::pair{*draw, Score(SCORE_DRAW)};
        } else if (db &&
                   (!twice_.empty() || root_.reversible_plies() + SCORE_DB_WIN + db->second >= NO_PROGRESS_PLIES)) {
            if (auto m = saving_defence(root_, root_moves, twice_, stop_proof))
                db = std::pair{*m, Score(SCORE_DRAW)};
        }
    } else if (db && conversion_ > 0 &&
               (!twice_.empty() || root_.reversible_plies() + SCORE_DB_WIN - db->second >= NO_PROGRESS_PLIES)) {
        const Draw draw = draw_after(db->first, true);
        if (draw != Draw::None) {
            std::vector<Move> safe;
            for (const Move& m : root_moves)
                if (draw_after(m, true) == Draw::None) safe.push_back(m);
            if (auto alt = egdb_root_move(root_, safe))
                db = alt;
            else
                db->second = SCORE_DRAW;  // the opponent can draw, so this is no longer a proven win
        }
        // Even a move that passes both immediate checks may have to revisit a board from the game
        // several moves later. Check all defences before claiming it, or find another route.
        if (db->second >= SCORE_KNOWN_WIN)
            db = prove_conversion(root_, root_moves, twice_, db->first, stop_proof);
    }
    if (db.has_value()) {
        result.best = db->first;
        result.score = db->second;
        result.pv = {db->first};
        result.time_ms = elapsed_ms(tc.start);
        if (on_info) {
            SearchInfo info;
            info.score = result.score;
            info.pv = result.pv;
            on_info(info);
        }
        return result;
    }
    // Without distances, apply the same preference before searching, even when stopped before the first
    // iteration. When every table win allows a draw, keep those wins: the opponent may miss the draw.
    std::optional<Move> emergency;
    if (conversion_ > 0 && !analysis) {
        std::vector<Move> winning, safe;
        for (const Move& m : root_moves) {
            Position c = root_;
            c.make_move(m);
            MoveList replies;
            generate_moves(c, replies);
            if (!replies.empty() && game_value(c) != egdb::Wld::Loss) continue;
            winning.push_back(m);
            if (!limits.infinite && root_.reversible_plies() && draw_after(m, true) == Draw::None) safe.push_back(m);
        }
        if (safe.size() > 1 && (!twice_.empty() || root_.reversible_plies() + 6 >= NO_PROGRESS_PLIES)) {
            auto candidates = safe;
            avoid_short_draws(root_, twice_, candidates);
            // Removing a refuted move can affect reductions and hash reuse among
            // the remaining moves. Keep the original list for a real search
            // unless the check has ruled out all but one choice.
            if (candidates.size() == 1) safe = std::move(candidates);
            else emergency = candidates.front();
        }
        if (!winning.empty()) root_moves = safe.empty() ? std::move(winning) : std::move(safe);
    }
    // A drawn root keeps the draw. A completed search does not play into a database loss, but one stopped before it
    // has scored a move plays the first root move: leave out the moves whose child the database gives as a win for
    // the opponent, unless none would remain. A child the database does not know (its probe failed) is kept.
    if (db_root && conversion_ == 0 && !analysis && !limits.infinite) {
        std::vector<Move> holding;
        for (const Move& m : root_moves) {
            Position c = root_;
            c.make_move(m);
            if (game_value(c) != egdb::Wld::Win) holding.push_back(m);
        }
        if (!holding.empty()) root_moves = std::move(holding);
    }

    // Avoid list: drop excluded root moves, unless that would leave none. Not from a root the database knows:
    // there it could leave only a winning move that repeats the position for the third time, or only moves that
    // lose a drawn position.
    if (avoid_ && avoid_->avoid_size() && !analysis && !db_root) {
        std::vector<Move> kept;
        for (const Move& m : root_moves)
            if (!avoid_->avoids(root_, m)) kept.push_back(m);
        if (!kept.empty()) root_moves = std::move(kept);
    }

    // No book move in the middle of a run of king moves: book scores are backed up without regard to repetition,
    // so following them there can walk in a circle.
    // Nor from a root the database knows: the search plays those with exact values (a book move could give away
    // a win or a draw).
    if (book_ && limits.use_book && !limits.infinite && !analysis && !book_->empty() &&
        root_.reversible_plies() == 0 && !db_root) {
        book_seed_ = book_seed_ * 6364136223846793005ull + 1442695040888963407ull;
        if (auto m = book_->probe(root_, book_margin_, book_seed_ >> 33, avoid_.get())) {
            result.from_book = true;
            for (const Book::Entry& e : book_->lookup(root_))
                if (Book::to_move(root_, e) == m) result.score = e.score;
            result.best = *m;
            result.pv = {*m};
            if (on_info) {
                SearchInfo info;
                info.score = result.score;
                info.pv = result.pv;
                on_info(info);
            }
            return result;
        }
    }
    // Book and direct table moves never use reductions. Build the table
    // before starting workers and reuse it across searches and games.
    const std::array coefficients{params.lmr_base, params.lmr_mult, int(params.lmr_fine != 0)};
    const double unit = params.lmr_fine ? 1.0 : 100.0;
    if (lmr_coefficients_ != coefficients) {
        double logs[64];
        for (int d = 1; d < 64; ++d) logs[d] = std::log(double(d));
        for (int d = 1; d < 64; ++d)
            for (int i = 1; i < 64; ++i)
                lmr_[d][i] = int((params.lmr_base + logs[d] * logs[i] * params.lmr_mult) / unit);
        lmr_coefficients_ = coefficients;
    }
    for (auto& w : workers_) w->setup(root_, history_, root_moves);

    std::vector<std::thread> helpers;
    for (std::size_t i = 1; i < workers_.size(); ++i)
        helpers.emplace_back([this, i, &limits, &tc] { workers_[i]->iterate(limits, tc, nullptr); });
    workers_[0]->iterate(limits, tc, &on_info);
    stop_ = true;
    for (auto& t : helpers) t.join();

    const Worker& main = *workers_[0];
    result.best = main.roots[0].move;
    result.score = main.roots[0].score == -SCORE_INF ? main.roots[0].prev_score : main.roots[0].score;
    // Stopped before any root move was scored: nothing is known about the position, which is not a loss.
    if (result.score == -SCORE_INF) result.score = SCORE_DRAW;
    result.depth = main.completed_depth;
    result.completed_score = main.completed_score;
    result.partial = main.partial;
    result.pv = main.roots[0].pv;
    if (emergency && result.depth == 0 && !result.partial) {
        result.best = *emergency;
        result.pv = {*emergency};
    }
    for (const auto& w : workers_) result.nodes += w->nodes.load();
    result.time_ms = elapsed_ms(tc.start);
    return result;
}

}  // namespace regicide
