// Runs every tunable search setting at both ends of its range, all switches, and random mixes of them.
//   search_terms_test experiments/search-tune/all.txt
// Each search must return a legal move, and an engine that has searched other positions with other settings must
// give the same result after new_game() as a fresh one: nothing may be read before the search has set it.
#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "bench.hpp"
#include "movegen.hpp"
#include "search.hpp"

using namespace regicide;

namespace {

int failures = 0;

struct Range {
    std::string name;
    int lo, hi;
};

void check(bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "FAIL: " << what << '\n';
    ++failures;
}

SearchResult run(Engine& e, const Position& p, int depth) {
    Limits limits;
    limits.depth = depth;
    limits.nodes = 10000;
    limits.use_book = false;
    e.new_game();
    e.set_position(p);
    return e.go(limits);
}

}  // namespace

int main(int argc, char** argv) {
    std::ifstream input(argc > 1 ? argv[1] : "");
    std::vector<Range> ranges;
    for (std::string line; std::getline(input, line);) {
        std::istringstream row(line.substr(0, line.find('#')));
        Range r;
        double start;
        if (row >> r.name >> start >> r.lo >> r.hi) ranges.push_back(r);
    }
    check(ranges.size() > 30, "read the parameter file");
    for (const char* name : {"tt_hist", "capture_hist", "tt_eval", "alternate_cut", "se_neg"})
        ranges.push_back({name, 0, 1});
    ranges.push_back({"contempt", 0, 50});
    ranges.push_back({"lmr_round", -100, 200});

    std::vector<std::string> specs{"", "lmr_fine=1"};
    std::string low = "lmr_fine=1", high = "lmr_fine=1";
    for (const Range& r : ranges) {
        SearchParams p;
        check(p.set(r.name, r.lo) && p.get(r.name) == r.lo && p.set(r.name, r.hi) && p.get(r.name) == r.hi,
              "set and read back " + r.name);
        for (const int v : {r.lo, r.hi}) specs.push_back("lmr_fine=1," + r.name + '=' + std::to_string(v));
        low += ',' + r.name + '=' + std::to_string(r.lo);
        high += ',' + r.name + '=' + std::to_string(r.hi);
    }
    specs.push_back(low);
    specs.push_back(high);
    std::mt19937 rng(20261223);
    for (int i = 0; i < 40; ++i) {
        std::string mix = "lmr_fine=1";
        for (const Range& r : ranges) mix += ',' + r.name + '=' + std::to_string(rng() & 1 ? r.lo : r.hi);
        specs.push_back(mix);
    }

    const std::vector<Position> positions = bench_positions();
    Engine used;
    used.set_hash_mb(1);
    std::size_t at = 0;
    for (const std::string& spec : specs) {
        for (int k = 0; k < 3; ++k) {
            const Position& p = positions[at++ % positions.size()];
            auto fresh = std::make_unique<Engine>();
            fresh->set_hash_mb(1);
            used.params = SearchParams();
            check(fresh->params.set_all(spec) && used.params.set_all(spec), "known names in " + spec);
            const SearchResult want = run(*fresh, p, 11), got = run(used, p, 11);
            MoveList legal;
            generate_moves(p, legal);
            check(std::find(legal.begin(), legal.end(), want.best) != legal.end(), "legal move with " + spec);
            check(want.nodes == got.nodes && want.score == got.score && want.pv == got.pv,
                  "a used engine repeats a fresh one with " + spec);
        }
    }
    std::cout << specs.size() << " settings, " << failures << " failures\n";
    return failures ? 1 : 0;
}
