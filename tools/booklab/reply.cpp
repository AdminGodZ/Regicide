// Start with the three ballot moves. Ask the side to move at the target
// to play all of its earlier turns on the clock. Stop at the first deviation.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "cb_api.h"
#include "checkers.hpp"
#include "engine_process.hpp"

namespace {

using cbt::Board;
using match::Clock;

void probe(match::Engine& engine, double increment, const std::string& id, std::istringstream& in) {
    Board board = Board::start();
    std::vector<Board> window{board};
    std::vector<cbt::Move> moves;
    for (std::string token; in >> token;) {
        const auto move = cbt::parse_move(board, token);
        if (!move) throw std::runtime_error(id + ": illegal move " + token);
        if (board.is_conversion(*move)) window.clear();
        board = board.after(*move);
        if (window.size() >= 79 || std::count(window.begin(), window.end(), board) >= 2)
            throw std::runtime_error(id + ": line reached a draw by rule");
        window.push_back(board);
        moves.push_back(*move);
    }
    if (moves.size() < 3 || board.legal_moves().empty()) throw std::runtime_error(id + ": incomplete ballot or terminal");
    const auto side = board.stm;
    board = Board::start();
    std::string position = "position startpos moves";
    bool first = true;
    double bank = 0;
    if (!engine.new_game()) throw std::runtime_error(id + ": newgame failed");
    for (std::size_t ply = 0; ply <= moves.size(); ++ply) {
        const bool target = ply == moves.size();
        if (target || (ply >= 3 && board.stm == side)) {
            bank += increment;
            const double t = cbt::cb_maxtime_for_non_incremental_tc(bank, increment);
            char go[128];
            std::snprintf(go, sizeof go, "go maxtime %.4f%s", t, first ? " reset" : "");
            first = false;
            auto seconds = [](double s) {
                return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s));
            };
            const auto stop = Clock::now() + seconds(4 * t + 0.25);
            auto reply = engine.go(position, go, stop, stop + seconds(std::max(2.0, t)));
            if (reply.status != match::GoResult::Status::Ok)
                throw std::runtime_error(id + ": search failed " + reply.detail);
            const auto actual = cbt::parse_move(board, reply.move);
            if (!actual) throw std::runtime_error(id + ": illegal reply " + reply.move);
            if (reply.claim.empty()) reply.claim = "unknown";
            if (reply.claim != "unknown" && reply.claim != "win" && reply.claim != "draw" && reply.claim != "loss")
                throw std::runtime_error(id + ": invalid claim " + reply.claim);
            const bool deviated = !target && !actual->same_effect(moves[ply]);
            const bool claimed = reply.claim != "unknown";
            const char* status = target ? "reply" : deviated ? "deviation" : claimed ? "claim" : "prefix";
            for (char& c : reply.info)
                if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            std::cout << id << '\t' << ply + 1 << '\t' << status << '\t' << board.fen() << '\t'
                      << (target ? "-" : cbt::move_to_pdn(moves[ply])) << '\t' << cbt::move_to_pdn(*actual) << '\t'
                      << board.after(*actual).fen() << '\t' << reply.claim << '\t' << bank << '\t' << t << '\t'
                      << reply.charged() << '\t' << reply.elapsed << '\t' << reply.info << '\n';
            if (target || deviated || claimed) return;
            bank -= reply.charged();
        }
        position += " " + cbt::move_to_pdn(moves[ply]);
        board = board.after(moves[ply]);
    }
}

}  // namespace

int main(int argc, char** argv) try {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    match::EngineSpec spec;
    spec.label = "probe";
    std::string log;
    double increment = 0.5;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--") {
            spec.argv.assign(argv + i + 1, argv + argc);
            break;
        }
        if (arg == "--option" && i + 1 < argc) spec.cmds.push_back(argv[++i]);
        else if (arg == "--log" && i + 1 < argc) log = argv[++i];
        else if (arg == "--movetime" && i + 1 < argc) {
            std::size_t n;
            const std::string s = argv[++i];
            increment = std::stod(s, &n);
            if (n != s.size() || !std::isfinite(increment) || increment <= 0 || increment > 3600)
                throw std::runtime_error("invalid movetime");
        } else if (arg == "--allow-rejected-options") spec.allow_rejected = true;
        else throw std::runtime_error("bad argument " + arg);
    }
    if (log.empty() || spec.argv.empty())
        throw std::runtime_error("usage: booklab_reply --log FILE [--movetime SEC] [--option COMMAND]... -- HOST [ARGS]");
    match::Engine engine(std::move(spec), log);
    std::string err;
    if (!engine.launch(err)) throw std::runtime_error(err);
    std::cerr << "probing " << engine.name() << " at " << increment << "s/move with CheckerBoard banking\n";
    std::cout << std::fixed << std::setprecision(6)
              << "id\tply\tstatus\tfen\texpected\tmove\tafter\tclaim\tbank\tmaxtime\tcharged\telapsed\tinfo\n";
    std::unordered_set<std::string> seen;
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream input(line);
        std::string id;
        if (!(input >> id)) continue;
        if (!seen.insert(id).second) throw std::runtime_error("duplicate id " + id);
        probe(engine, increment, id, input);
        std::cout.flush();
        if (!std::cout) throw std::runtime_error("reply output failed");
    }
    if (!std::cin.eof() || std::cin.bad() || seen.empty()) throw std::runtime_error("missing or unreadable input");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
