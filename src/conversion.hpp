#pragma once

#include <functional>
#include <utility>
#include <vector>

#include "eval.hpp"

namespace regicide {

// A won MTC root where old repetitions or the clock can invalidate a table win. The caller supplies
// a WLD-preserving fallback. A decisive score requires a route to progress against every defence.
std::pair<Move, Score> prove_conversion(const Position& root, const std::vector<Move>& moves,
                                       const std::vector<Position>& twice, Move fallback,
                                       const std::function<bool()>& stop);

}  // namespace regicide
