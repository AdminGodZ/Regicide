// Generate candidate positions and remove prior test and training contacts.
//   panelgen generate EGDB judge.nnue FIRST COUNT WORKERS > candidates.tsv
//   panelgen filter earlier.txt candidates.tsv TRAINING_FILE... > eligible.tsv
//
// The index seeds each walk independently. Generate disjoint index ranges in any order, concatenate
// their output, then filter by index. An older evaluator judges both sides.
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "datafile.hpp"
#include "egdb/egdb.hpp"
#include "movegen.hpp"
#include "search.hpp"

using namespace regicide;

namespace {

int number(std::string_view text, int minimum = 1) {
    int n;
    const auto end = text.data() + text.size();
    const auto [last, ec] = std::from_chars(text.data(), end, n);
    if (ec != std::errc{} || last != end || n < minimum) throw std::runtime_error("invalid count");
    return n;
}

std::string candidate(Engine& engine, int index) {
    std::mt19937_64 rng(20261214ULL + 0x9e3779b97f4a7c15ULL * index);
    engine.new_game();
    Limits limits;
    limits.use_book = false;
    limits.nodes = 3000;
    Position p;
    std::vector<Position> history;
    std::string line;
    const int plies = 14 + int(rng() % 18);
    for (int i = 0; i < plies; ++i) {
        MoveList list;
        generate_moves(p, list);
        if (list.empty() || p.piece_count() < 11 || std::count(history.begin(), history.end(), p) >= 2) return {};
        Move m;
        if (i < 4 || rng() % 4 == 0)
            m = list[rng() % list.size()];
        else {
            engine.set_position(p, history);
            m = engine.go(limits).best;
        }
        line += " " + move_text(p, m);
        history.push_back(p);
        p.make_move(m);
    }
    MoveList legal;
    generate_moves(p, legal);
    if (p.piece_count() < 11 || p.reversible_plies() || legal.size() < 3 || legal[0].is_capture()) return {};
    engine.new_game();
    engine.set_position(p);
    limits.nodes = 50000;
    const int rough = std::abs(engine.go(limits).completed_score);
    if (rough < 10 || rough > 180) return {};
    limits.nodes = 600000;
    const int score = engine.go(limits).completed_score;
    if (std::abs(score) < 25 || std::abs(score) > 99) return {};
    return std::to_string(index) + "\t" + p.fen() + "\t" + std::to_string(score) + "\t" + line.substr(1) + "\n";
}

void generate(char** argv) {
    const int first = number(argv[4], 0), count = number(argv[5]), workers = number(argv[6]);
    if (first > 1000000000 - count || workers > 64) throw std::runtime_error("range or workers too large");
    auto judge = Evaluator::from_file(argv[3]);
    if (!judge || !judge->network() || !egdb::init(argv[2], 0) || egdb::max_pieces() != 8)
        throw std::runtime_error("need a judge network and eight-piece tables");
    std::mutex lock;
    std::atomic<int> next{0}, done{0};
    auto run = [&] {
        Engine engine;
        engine.set_hash_mb(4);
        engine.set_egdb_pieces(8);
        engine.set_evaluator(judge);
        for (int i; (i = next++) < count;) {
            const auto row = candidate(engine, first + i);
            if (!row.empty()) {
                std::lock_guard guard(lock);
                std::cout << row;
            }
            if (++done % 1000 == 0) {
                std::lock_guard guard(lock);
                std::cerr << done << '/' << count << " tried\n";
                std::cout.flush();
            }
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < workers; ++i) threads.emplace_back(run);
    for (auto& t : threads) t.join();
    std::cerr << "completed [" << first << ", " << first + count << ")\n";
}

// Exact identity, independent of file flags, the search hash and all scores. Index both orientations
// so the large training-file scan has a single lookup per record.
struct Board {
    Bitboard black, white, kings;
    Color stm;
    bool operator==(const Board&) const = default;
    Board flip() const {
        auto reverse = [](Bitboard b) {
            Bitboard flipped = 0;
            while (b) flipped |= bit(31 - pop_lsb(b));
            return flipped;
        };
        return {reverse(white), reverse(black), reverse(kings), ~stm};
    }
};

struct Hash {
    std::size_t operator()(const Board& b) const {
        return ((std::uint64_t(b.black) << 32 | b.white) * 0x9e3779b97f4a7c15ULL) ^
               ((2ULL * b.kings + b.stm) * 0xbf58476d1ce4e5b9ULL);
    }
};

Board board(const Position& p) { return {p.pieces(BLACK), p.pieces(WHITE), p.kings(), p.side_to_move()}; }

void filter(int argc, char** argv) {
    std::ifstream old(argv[2]), input(argv[3]);
    if (!old || !input) throw std::runtime_error("missing panels");
    std::unordered_map<Board, int, Hash> ids;
    std::string line;
    while (std::getline(old, line)) {
        std::istringstream row(line);
        Position p;
        std::string fen;
        if (!(row >> fen) || !p.set_fen(fen)) throw std::runtime_error("bad old panel");
        ids.emplace(board(p), -1);
        ids.emplace(board(p).flip(), -1);
    }
    if (old.bad() || ids.empty()) throw std::runtime_error("cannot read old panel");
    struct Entry {
        int index, score;
        std::string fen, moves;
        Board key;
        bool excluded = false;
    };
    std::vector<Entry> pool;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        Entry e{};
        Position p;
        if (!(row >> e.index >> e.fen >> e.score) || e.index < 0 || e.score < -99 || e.score > 99 ||
            std::abs(e.score) < 25)
            throw std::runtime_error("bad candidate row");
        std::string text;
        std::vector<Position> history;
        while (row >> text) {
            Move m;
            if (history.size() >= 31 || std::count(history.begin(), history.end(), p) >= 2 ||
                !parse_move(p, text, m) || move_text(p, m) != text)
                throw std::runtime_error("bad opening");
            history.push_back(p);
            e.moves += (e.moves.empty() ? "" : " ") + text;
            p.make_move(m);
        }
        MoveList legal;
        generate_moves(p, legal);
        if (history.size() < 14 || p.fen() != e.fen || p.reversible_plies() || p.piece_count() < 11 ||
            legal.size() < 3 || legal[0].is_capture())
            throw std::runtime_error("ineligible start or opening replay mismatch");
        e.key = board(p);
        pool.push_back(std::move(e));
    }
    if (input.bad() || pool.empty()) throw std::runtime_error("cannot read candidates");
    std::ranges::sort(pool, {}, &Entry::index);
    for (int i = 0; i < int(pool.size()); ++i) {
        auto& e = pool[i];
        if (i && pool[i - 1].index == e.index) throw std::runtime_error("duplicate walk index");
        e.excluded = !ids.emplace(e.key, i).second;
        ids.emplace(e.key.flip(), i);
    }
    for (int i = 4; i < argc; ++i) {
        std::ifstream data(argv[i], std::ios::binary);
        std::array<DataRecord, 8192> buf;
        std::uint64_t n = 0, removed = 0;
        while (data) {
            data.read(reinterpret_cast<char*>(buf.data()), sizeof buf);
            if (data.gcount() % sizeof(DataRecord)) throw std::runtime_error("partial record");
            const auto got = std::size_t(data.gcount()) / sizeof(DataRecord);
            n += got;
            for (std::size_t j = 0; j < got; ++j) {
                const auto& r = buf[j];
                auto it = ids.find({r.black, r.white, r.kings, r.color()});
                if (it != ids.end() && it->second >= 0 && !pool[it->second].excluded) {
                    pool[it->second].excluded = true;
                    ++removed;
                }
            }
        }
        if (!data.eof() || data.bad() || !n) throw std::runtime_error(std::string("cannot read ") + argv[i]);
        std::cerr << argv[i] << " records " << n << " removed " << removed << '\n';
    }
    // Keep the move witness for a separate replay with the match referee.
    // freeze.py balances the surviving positions before any games are played.
    for (const auto& e : pool) {
        if (e.excluded) continue;
        std::cout << e.index << '\t' << e.fen << '\t' << e.score << '\t' << e.moves << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc == 7 && std::string_view(argv[1]) == "generate")
        generate(argv);
    else if (argc >= 5 && std::string_view(argv[1]) == "filter")
        filter(argc, argv);
    else
        throw std::runtime_error("use generate or filter (see panel.cpp)");
    std::cout.flush();
    return std::cout ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
