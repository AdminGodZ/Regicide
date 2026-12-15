// Cross-check the engine's bit masks against the independent referee's square-by-square jumps.
#include <algorithm>
#include <iostream>

#include "checkers.hpp"
#include "movegen.hpp"

using namespace regicide;

namespace {

Bitboard squares(std::uint32_t pdn) {
    Bitboard result = 0;
    while (pdn) result |= bit(from_pdn(pop_lsb(pdn) + 1));
    return result;
}

bool matches(const cbt::Board& b, Position& pos) {
    const Color us = b.stm == cbt::Color::Black ? BLACK : WHITE;
    pos.set(squares(b.black), squares(b.white), squares(b.kings), us);
    MoveList actual;
    generate_captures(pos, actual);
    auto reference = b.legal_moves();
    if (!reference.empty() && !reference.front().is_capture()) reference.clear();
    if (actual.size() != reference.size()) return false;
    Bitboard starts = 0;
    for (const cbt::Move& jump : reference) {
        const Move m{std::uint8_t(from_pdn(jump.from + 1)), std::uint8_t(from_pdn(jump.to + 1)),
                     squares(jump.captures)};
        if (std::find(actual.begin(), actual.end(), m) == actual.end()) return false;
        starts |= bit(m.from);
    }
    return capturers(pos, us) == starts;
}

}  // namespace

int main() {
    // A man can traverse at most three jumps. Try every placement of one to three
    // opposing pieces around every legal start, then repeat with a king moving.
    Position pos;
    int checked = 0;
    for (int i = 0; i < 32; ++i)
        for (int j = i; j < 32; ++j)
            for (int k = j; k < 32; ++k) {
                if (i == j && j != k) continue;  // one representation per two-piece set
                const auto opp = cbt::bit(i) | cbt::bit(j) | cbt::bit(k);
                for (auto free = ~opp; free;) {
                    const int sq = pop_lsb(free);
                    const auto own = cbt::bit(sq);
                    for (Color us : {BLACK, WHITE})
                        for (bool king : {false, true}) {
                            if (!king && (bit(from_pdn(sq + 1)) & promo_row(us))) continue;
                            const cbt::Board board{us == BLACK ? own : opp, us == WHITE ? own : opp,
                                                   king ? opp | own : opp,
                                                   us == BLACK ? cbt::Color::Black : cbt::Color::White};
                            if (!matches(board, pos)) {
                                std::cerr << "capture mismatch at " << board.fen() << '\n';
                                return 1;
                            }
                            ++checked;
                        }
                }
            }
    std::cout << checked << " jump positions checked\n";
    return checked == 120 * (31 + 465 + 4495) ? 0 : 1;
}
