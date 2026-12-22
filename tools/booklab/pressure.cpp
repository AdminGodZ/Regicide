// Reproducible, independent cold searches from legal three-move ballots and their continuations.
// booklab_pressure EGDB NET|builtin WORKERS HASH_MiB < requests.tsv > searches.tsv
// Each line: unique-id  node-limit  -|*|?|move  opening-moves...
// - unrestricted, * every move separately, ? list only, a specific move restricts the search.
// Only a completed iteration may supply a score. The truncated search is reported separately.
#include <algorithm>
#include <atomic>
#include <charconv>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_set>

#include "book.hpp"
#include "egdb/egdb.hpp"
#include "movegen.hpp"
#include "movetext.hpp"
#include "search.hpp"

using namespace regicide;

namespace {

std::uint64_t positive(std::string_view s) {
    std::uint64_t n;
    const auto end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, n);
    if (ec != std::errc{} || ptr != end || !n) throw std::runtime_error("invalid positive integer");
    return n;
}

struct Job {
    std::string id, choice;
    std::uint64_t nodes = 0;
    Position root;
    std::vector<Position> history;
};

Move checked(const Position& pos, const std::string& text) {
    Move m;
    if (!parse_move(pos, text, m) || booklab::matching_moves(pos, text) != 1)
        throw std::runtime_error("illegal or ambiguous move " + text + " at " + pos.fen());
    return m;
}

std::vector<Job> read() {
    std::vector<Job> jobs;
    std::unordered_set<std::string> ids;
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream in(line);
        Job job;
        std::string nodes;
        if (!(in >> job.id >> nodes >> job.choice) || !ids.insert(job.id).second)
            throw std::runtime_error("malformed request or duplicate id");
        job.nodes = positive(nodes);
        for (std::string text; in >> text;) {
            const Move m = checked(job.root, text);
            job.history.push_back(job.root);
            job.root.make_move(m);
            if (job.root.reversible_plies() >= NO_PROGRESS_PLIES ||
                std::count(job.history.begin(), job.history.end(), job.root) >= 2)
                throw std::runtime_error(job.id + ": ended by rule");
        }
        if (job.history.size() < 3 || job.root.piece_count() <= 8)
            throw std::runtime_error(job.id + ": need an opening and at least nine pieces");
        if (job.choice != "-" && job.choice != "*" && job.choice != "?") checked(job.root, job.choice);
        jobs.push_back(std::move(job));
    }
    if (!std::cin.eof() || std::cin.bad() || jobs.empty()) throw std::runtime_error("empty or unreadable input");
    return jobs;
}

std::string run(Engine& engine, const Book& book, const Job& job) {
    std::ostringstream out;
    const auto& p = job.root;
    const auto stock = book.probe(p);
    MoveList legal;
    generate_moves(p, legal);
    if (legal.empty()) throw std::runtime_error(job.id + ": no legal moves");
    const bool list = job.choice == "?";
    const bool every = job.choice == "*" || list;
    const bool free = job.choice == "-";
    for (std::size_t i = 0; i < (every ? legal.size() : 1); ++i) {
        const Move chosen = every ? legal[i] : free ? Move{} : checked(p, job.choice);
        SearchResult result;
        SearchInfo last;
        std::string trace;
        if (!list) {
            engine.new_game();
            engine.set_position(p, job.history);
            Limits limits;
            limits.nodes = job.nodes;
            limits.use_book = false;
            // Include a sole forced move explicitly as well. A quick forced response
            // does not evaluate the continuation at the requested node budget.
            if (!free) limits.searchmoves = {chosen};
            else if (legal.size() == 1) limits.searchmoves = {legal[0]};
            result = engine.go(limits, [&](const SearchInfo& info) {
                last = info;
                if (info.pv.empty()) return;
                trace += (trace.empty() ? "" : " ") + std::to_string(info.depth) + "/" +
                         std::to_string(info.nodes) + "/" + std::to_string(info.score) + "/" +
                         move_text(p, info.pv.front());
            });
            if (last.depth < 1 || last.pv.empty() || last.score != result.completed_score ||
                last.depth != result.depth || (!free && last.pv[0] != chosen) || result.from_book)
                throw std::runtime_error(job.id + ": missing or inconsistent completed search");
        }
        const auto move = list ? chosen : last.pv[0];
        Position after = p;
        after.make_move(move);
        MoveList replies;
        generate_moves(after, replies);
        out << job.id << '\t' << job.choice << '\t' << p.fen() << '\t' << legal.size() << '\t'
            << (stock ? move_text(p, *stock) : "-") << '\t' << move_text(p, move) << '\t'
            << book.avoids(p, move) << '\t' << after.fen() << '\t' << replies.size() << '\t'
            << (list ? "-" : std::to_string(last.score)) << '\t' << last.depth << '\t' << last.seldepth
            << '\t' << last.nodes << '\t' << last.tbhits << '\t' << result.nodes << '\t' << result.partial
            << '\t' << (list ? "-" : move_text(p, result.best)) << '\t'
            << (list ? "-" : std::to_string(result.score)) << '\t' << trace << '\t';
        Position current = p;
        for (std::size_t j = 0; j < last.pv.size(); ++j) {
            const Move m = last.pv[j];
            const auto text = move_text(current, m);
            if (checked(current, text) != m) throw std::runtime_error("PV mismatch at " + current.fen());
            out << (j ? " " : "") << text;
            current.make_move(m);
        }
        // If the opponent must jump, passing it an immediate reply test
        // measures no choice. Follow compulsory moves and Regicide's actual
        // book until the opponent has a genuine choice. Never use the book
        // to predict that opponent's reply.
        out << '\t' << p.reversible_plies() << '\t';
        if (list) {
            Position target = after;
            for (int steps = 0; steps < 8 && !replies.empty() && target.piece_count() > 8; ++steps) {
                Move next;
                if (replies.size() == 1)
                    next = replies[0];
                else if (target.side_to_move() == p.side_to_move() && !target.reversible_plies()) {
                    auto forced = book.probe(target);
                    if (!forced) break;
                    next = *forced;
                } else {
                    break;
                }
                out << (steps ? " " : "") << move_text(target, next);
                target.make_move(next);
                replies.clear();
                generate_moves(target, replies);
            }
            out << '\t' << target.fen() << '\t' << replies.size();
        } else {
            out << "\t\t";
        }
        out << '\n';
    }
    return out.str();
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc != 5) throw std::runtime_error("use booklab_pressure EGDB NET|builtin WORKERS HASH_MiB");
    const auto workers = positive(argv[3]), hash = positive(argv[4]);
    if (workers > 64 || hash > 1024) throw std::runtime_error("invalid workers or hash");
    const auto jobs = read();
    const auto net = std::string_view(argv[2]) == "builtin" ? Evaluator::builtin() : Evaluator::from_file(argv[2]);
    const auto book = Book::builtin();
    if (!net || !net->network() || !book || book->empty() || !egdb::init(argv[1], 0) ||
        egdb::max_pieces() != 8 || egdb::max_mtc_pieces() < 6)
        throw std::runtime_error("need a real network, embedded book and WLD8/MTC6");
    std::cout << "id\tchoice\tfen\tlegal\tbook\tmove\tavoided\tafter\treplies\tscore\tdepth\tseldepth"
                 "\tcompleted_nodes\ttbhits\tnodes\tpartial\traw_move\traw_score\ttrace\tpv"
                 "\treversible\textra\ttarget\ttarget_legal\n";
    std::mutex output;
    std::atomic<std::size_t> next{0};
    std::atomic<bool> failed{false};
    auto work = [&] {
        try {
            Engine engine;
            engine.set_hash_mb(hash);
            engine.set_egdb_pieces(8);
            engine.set_evaluator(net);
            for (std::size_t i; !failed && (i = next++) < jobs.size();) {
                auto rows = run(engine, *book, jobs[i]);
                std::lock_guard lock(output);
                std::cout << rows << std::flush;
                if (!std::cout) throw std::runtime_error("output failed");
            }
        } catch (const std::exception& e) {
            failed = true;
            std::lock_guard lock(output);
            std::cerr << e.what() << '\n';
        }
    };
    std::vector<std::jthread> pool;
    for (std::size_t t = 0; t < workers; ++t) pool.emplace_back(work);
    for (auto& t : pool) t.join();
    return failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
