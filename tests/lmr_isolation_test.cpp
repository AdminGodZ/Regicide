// Late-move reductions are per engine: an engine that searches with other LMR parameters in the middle of this
// engine's search must not change its result. The other engine runs from this one's info callback after depth 1,
// so the interleaving is deterministic; with a shared reduction table it overwrote this search's reductions.
#include <iostream>
#include <string>

#include "position.hpp"
#include "search.hpp"

using namespace regicide;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

Limits to_depth(int d) {
    Limits l;
    l.depth = d;
    l.use_book = false;
    return l;
}

}  // namespace

int main() {
    Engine isolated, a, b;
    for (Engine* e : {&isolated, &a, &b}) e->set_hash_mb(1);
    b.params.lmr_base = 4000;
    b.params.lmr_mult = 0;

    isolated.set_position(Position());
    const SearchResult expected = isolated.go(to_depth(6));

    bool called = false;
    a.set_position(Position());
    const SearchResult got = a.go(to_depth(6), [&](const SearchInfo& info) {
        if (info.depth != 1 || called) return;
        called = true;
        b.set_position(Position());
        b.go(to_depth(1));
    });
    std::cout << "isolated " << expected.score << '/' << expected.nodes << " nodes, interleaved " << got.score << '/'
              << got.nodes << " nodes\n";
    check(called, "the other engine searched during this search");
    check(got.score == expected.score && got.best == expected.best && got.nodes == expected.nodes,
          "another engine's LMR parameters do not alter this search");

    // Change one coefficient at a time, then restore the defaults. A new
    // game clears learned ordering and hash state without changing parameters.
    for (const auto [base, mult] : {std::pair{4000, 45}, {4000, 0}, {0, 0}, {0, 180}, {60, 180}, {60, 45}}) {
        Engine fresh;
        fresh.set_hash_mb(1);
        for (Engine* e : {&fresh, &a}) {
            e->params.lmr_base = base;
            e->params.lmr_mult = mult;
        }
        const auto run = [](Engine& e) {
            e.new_game();
            e.set_position(Position());
            return e.go(to_depth(7));
        };
        const auto control = run(fresh);
        for (int repeat = 0; repeat < 2; ++repeat) {
            const auto current = run(a);
            check(current.nodes == control.nodes && current.score == control.score && current.pv == control.pv,
                  "reused reductions match a fresh engine at " + std::to_string(base) + "/" + std::to_string(mult));
        }
    }
    return failures == 0 ? 0 : 1;
}
