#pragma once

#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "eval.hpp"

namespace regicide {

// A won MTC root where old repetitions or the clock can invalidate a table win. The caller supplies
// a WLD-preserving fallback. A decisive score requires a route to progress against every defence.
std::pair<Move, Score> prove_conversion(const Position& root, const std::vector<Move>& moves,
                                       const std::vector<Position>& twice, Move fallback,
                                       const std::function<bool()>& stop);

// Drop WLD-winning choices with a short drawing defence if another candidate
// survives. The caller already checked the move and its immediate reply.
void avoid_short_draws(const Position& root, const std::vector<Position>& twice, std::vector<Move>& moves);

// A lost MTC root can sometimes hold a draw by forcing the opponent back
// through a repeated board or past the no-progress deadline.
std::optional<Move> saving_defence(const Position& root, const std::vector<Move>& moves,
                                   const std::vector<Position>& twice, const std::function<bool()>& stop);

}  // namespace regicide
