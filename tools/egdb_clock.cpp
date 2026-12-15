// Which theoretical six-piece wins are draws under the match referee's 79-ply rule?
// A reversible segment keeps the placement of both sides' men fixed. Solve only
// placements with an overlong MTC, and those with a man move to a new draw. Everywhere
// else decreasing MTC forces progress in time and every reset starts a valid win.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <vector>

#include "egdb/build.hpp"
#include "egdb/clock.hpp"
#include "egdb/store.hpp"
#include "egdb/verify.hpp"

using namespace regicide;
using namespace regicide::egdb;
using namespace regicide::egdb::detail;

namespace {

constexpr int LIMIT = MATCH_DRAW_PLIES;

// Fixed men in one orientation. Each noncapturing man move, including a
// promotion, reduces the total remaining steps to promotion by exactly one.
using Men = std::pair<Bitboard, Bitboard>;
std::set<std::pair<int, Men>> pending;
using Board = std::array<Bitboard, 4>;
std::set<Board> draws;
std::set<std::uint64_t> corrections;

Board key(const Pos& p) { return {p.sm, p.sk, p.om, p.ok}; }

void schedule(const Pos& p) {
    int steps = 0;
    for (Bitboard b : {p.sm, rev(p.om)})
        while (b) steps += row_of(pop_lsb(b));
    const Men men = std::min(Men{p.sm, p.om}, Men{rev(p.om), rev(p.sm)});
    pending.emplace(steps, men);
}

// Find every overlong MTC, ignoring padding, captures and undecided positions.
// Read runs directly so a scan does not require billions of random probes.
void seed() {
    std::uint64_t count = 0;
    for (int n = 2; n <= 6; ++n)
        for (const Material m : materials_with(n)) {
            const auto* table = slice_tab(TableKind::Mtc, m);
            for (int x = 0; x < 7; ++x)
                for (int y = 0; y < 7; ++y) {
                    const auto& s = table->sub[x][y];
                    if (s.kind != codec::Encoded::Packed) continue;
                    const auto dims = make_dims(m, x, y);
                    for (std::uint64_t i = 0; i < s.size;) {
                        const auto g = i >> codec::GROUP_SHIFT;
                        const auto* token = s.data + s.sup[g >> codec::SUPER_SHIFT] + s.grp[g];
                        const auto end = std::min(i + codec::GROUP, s.size);
                        int last = 0;
                        while (i < end) {
                            const auto t = *token++;
                            if (t < 224 || t == 255) last = t == 255 ? *token++ : t;
                            const int run = t < 224 || t == 255 ? 1 : codec::mtc::MRUN[t - 224];
                            if (last >= LIMIT) {
                                for (int j = 0; j < run; ++j) {
                                    Pos p;
                                    if (!unindex(dims, i + j, p) || has_capture(p) || lookup_wld(p) == Wld::Draw)
                                        continue;
                                    if (probe_mtc_canon(p) != last || m.a + m.b != 3 || m.c + m.d != 3)
                                        throw std::runtime_error("unexpected long distance at " + describe(p));
                                    ++count;
                                    schedule(p);
                                }
                            }
                            i += run;
                        }
                        if (i != end) throw std::runtime_error("invalid MTC run");
                    }
                }
        }
    std::cerr << "overlong " << count << " placements " << pending.size() << '\n';
}

// A king moves within this pair of arrays. The ordinary database index puts
// the two king ranks in its low digits, so each array is a contiguous range.
struct Side {
    SubDims dims;
    std::uint64_t start;
    struct Cell {
        Wld wld;
        std::uint8_t wait = 0;
        int depth = LIMIT;
        int old = 0, bound = LIMIT;
    };
    std::vector<Cell> cells;
    std::vector<std::size_t> next;

    Side(Bitboard own, Bitboard other) {
        Pos p{own, 0, other, 0};
        const int a = popcount(own), c = popcount(other);
        dims = make_dims({a, 3 - a, c, 3 - c}, adv_x(p), adv_y(p));
        start = index_of(dims, p);
        cells.resize(dims.nks * dims.nko);
    }

    template <class F>
    void walk(F f) {
        Cursor it(dims);
        it.set(start);
        for (std::size_t i = 0; i < cells.size(); ++i, it.next()) f(it.p, cells[i], i);
    }

    void init() {
        walk([&](const Pos& p, Cell& s, std::size_t i) {
            // Any capture leaves at most five pieces. The initial MTC scan
            // checks that all later progress is possible on a fresh clock.
            const bool capture = has_capture(p);
            s.wld = capture ? probe_canon(p) : lookup_wld(p);
            if (s.wld == Wld::Unknown) throw std::runtime_error("unknown WLD");
            if (s.wld == Wld::Draw) return;
            bool done = capture;
            if (!capture) {
                const bool attack = s.wld == Wld::Win;
                done = for_each_quiet(p, [&](const Pos& q, Quiet kind) {
                    if (kind == Quiet::King) {
                        // Immobilisation on the last ply takes precedence over the draw.
                        if (attack && !has_quiet_move(q) && !has_capture(q)) return true;
                        ++s.wait;
                    } else if (draws.contains(key(q))) {
                        if (!attack) ++s.wait;  // a drawing escape can never be resolved as a loss
                    } else if (attack && probe_canon(q) == Wld::Loss) {
                        return true;
                    }
                    return false;
                });
                done |= !attack && !s.wait;
            }
            if (done) {
                s.depth = 0;
                next.push_back(i);
            }
        });
    }

    Cell& cell(const Pos& p) { return cells.at(index_of(dims, p) - start); }

    void propagate(Side& parent, int depth, const std::vector<std::size_t>& current) const {
        for (const auto i : current) {
            Pos p;
            if (!unindex(dims, start + i, p)) throw std::runtime_error("invalid king index");
            for_each_unmove(p, [&](const Pos& q, bool man) {
                if (man) return;
                const auto j = index_of(parent.dims, q) - parent.start;
                auto& s = parent.cells.at(j);
                if (s.depth != LIMIT || s.wld == Wld::Draw || s.wld == cells[i].wld) return;
                if (s.wld == Wld::Loss && --s.wait) return;
                s.depth = depth;
                parent.next.push_back(j);
            });
        }
    }

    // Exact clock distances can be much shorter than MTC. Keep MTC wherever
    // it is a sufficient upper bound. Tighten the few king successors for
    // which using the old distance would break strict descent. For a winning
    // board one witness suffices. For a loss every reply must descend.
    void tighten(const Pos& p, Cell& s, Side& other) {
        if (!s.depth || s.depth == LIMIT) return;
        const bool attack = s.wld == Wld::Win;
        Pos choice;
        Cell* selected = nullptr;
        const bool ready = for_each_quiet(p, [&](const Pos& q, Quiet kind) {
            if (kind != Quiet::King) return false;
            auto& t = other.cell(q);
            if (!attack) {
                if (t.depth >= s.bound) throw std::runtime_error("invalid loss bound at " + describe(p));
                if (t.bound >= s.bound) {
                    t.bound = s.bound - 1;
                    other.tighten(q, t, *this);
                }
                return false;
            }
            if (t.wld != Wld::Loss || t.depth >= s.bound) return false;
            if (t.bound < s.bound) return true;
            if (!selected || t.bound < selected->bound) {
                selected = &t;
                choice = q;
            }
            return false;
        });
        if (attack && !ready) {
            if (!selected) throw std::runtime_error("missing win witness at " + describe(p));
            selected->bound = s.bound - 1;
            other.tighten(choice, *selected, *this);
        }
    }
};

// A fresh-clock draw can only change a different placement via an incoming
// noncapturing man move. Include the reverse of a promotion to a king.
void parents(const Pos& p) {
    const auto add = [](const Pos& q) {
        if (!has_capture(q) && lookup_wld(q) != Wld::Draw) schedule(q);
    };
    for_each_unmove(p, [&](const Pos& q, bool man) {
        if (man) add(q);
    });
    for (Bitboard b = p.ok & ROW_7; b;) {
        const int to = pop_lsb(b);
        for (int d = DL; d <= DR; ++d) {
            const int from = TB.nb[to][d];
            if (from < 0 || (p.occ() & bit(from))) continue;
            Pos q = p;
            q.ok ^= bit(to);
            q.om |= bit(from);
            add(flip(q));
        }
    }
}

std::uint64_t visited = 0, raised = 0, rescued = 0;

void solve(Men men) {
    Side a(men.first, men.second), b(rev(men.second), rev(men.first));
    a.init();
    b.init();
    for (int d = 1; d < LIMIT && (!a.next.empty() || !b.next.empty()); ++d) {
        std::vector<std::size_t> ca, cb;
        ca.swap(a.next);
        cb.swap(b.next);
        a.propagate(b, d, ca);
        b.propagate(a, d, cb);
    }
    const bool same = men == Men{rev(men.second), rev(men.first)};
    auto initial = [](const Pos& p, Side::Cell& s, std::size_t) {
        if (s.wld == Wld::Draw) return;
        s.old = has_capture(p) ? 0 : lookup_mtc(p);
        if (s.old < 0) throw std::runtime_error("missing MTC");
        // Keep the exact rank of a rescued win. Capping every overlong
        // distance at 78 makes a quick fallback indifferent to the clock.
        s.bound = s.old >= LIMIT ? s.depth : std::max(s.depth, s.old);
    };
    a.walk(initial);
    if (!same) b.walk(initial);
    a.walk([&](const Pos& p, Side::Cell& s, std::size_t) { a.tighten(p, s, same ? a : b); });
    if (!same) b.walk([&](const Pos& p, Side::Cell& s, std::size_t) { b.tighten(p, s, a); });
    auto collect = [&](const Pos& p, const Side::Cell& s, std::size_t) {
        ++visited;
        if (s.wld == Wld::Draw || has_capture(p)) return;
        const int old = s.old;
        if (s.depth == LIMIT && draws.insert(key(p)).second) parents(p);
        if (s.depth > old) ++raised;
        if (s.depth < LIMIT && old >= LIMIT) ++rescued;
        if (s.bound != old || s.depth == LIMIT) {
            if (!((p.sm & bit(31)) || (p.om & bit(0))) || s.bound < s.depth)
                throw std::runtime_error("unexpected correction at " + describe(p));
            corrections.insert((six_key(p) << 8) | s.bound);
        }
        if (s.depth > old || old >= LIMIT)
            std::cout << describe(p) << '\t' << int(s.wld) << '\t' << old << '\t' << s.depth << '\n';
    };
    a.walk(collect);
    if (!same) b.walk(collect);
}

}  // namespace

int main(int argc, char** argv) try {
    if ((argc != 2 && argc != 3) || !init(argv[1], 0) || max_pieces() < 6 || max_mtc_pieces() < 6)
        throw std::runtime_error("usage: egdb_clock DIR [clock.bin] (complete WLD and MTC through 6 pieces required)");
    seed();
    int groups = 0;
    while (!pending.empty()) {
        const auto [steps, men] = *pending.begin();
        pending.erase(pending.begin());
        solve(men);
        if (++groups % 250 == 0)
            std::cerr << "groups " << groups << " steps " << steps << " pending " << pending.size()
                      << " boards " << visited << " draws " << draws.size() << '\n';
    }
    std::cerr << "groups " << groups << " boards " << visited << " draws " << draws.size()
              << " raised " << raised << " rescued " << rescued << " entries " << corrections.size() << '\n';
    if (argc == 3) {
        std::ofstream out(argv[2], std::ios::binary);
        // Sorted six-byte records. One byte for the bound, then five for the full 36-bit key.
        for (const auto value : corrections)
            for (int i = 0; i < 6; ++i) out.put(char(value >> (8 * i)));
        out.close();
        if (!out) throw std::runtime_error("cannot write generated corrections");
    }
    return !std::cout.flush();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
