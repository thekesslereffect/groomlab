// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "groomlab/math.h"

namespace groomlab {

class StrandSet;

// Which strands grow on which (Scatter Along's parentId and parentU; a parent that itself grows on
// another: stemId and stemU), as levels: branches, the twigs on them, the sprigs on those. Nodes
// after them that move strands keep each strand on the one it grows on (Riding).
struct StrandLinks {
    static constexpr std::uint32_t kNone = 0xFFFFFFFFu;
    std::vector<std::uint32_t> parent;  // per strand, the strand it grows on (kNone: none, or not in the set)
    std::vector<float> place;           // per strand, where along that one, 0 root .. 1 tip
    std::vector<std::vector<std::uint32_t>> levels;  // levels[0]: the strands that grow on none; then those on them...
    bool any() const { return levels.size() > 1; }
};

// Whether `strands` may hold strands grown along others and those others (their channels alone).
bool hasStrandLinks(const StrandSet& strands);
StrandLinks strandLinks(const StrandSet& strands);

// How a node that moves strands treats the ones grown along others, so that they stay on them. The
// graph does it for every node (evaluateRiding), so no operator needs to know of them.
enum class Riding {
    None,   // it leaves their parents still, knows them itself (Clump, Wet), or moves no points: as it makes them
    Force,  // pushes toward the world (Wind, Gravity, Collide): a level at a time, each carried to where
            // its parents went and pushed there, so nothing turns past the way it is pushed
    Shape,  // shapes each strand on its own (Noise, Curl, Length): what it made of a strand, carried along
    Aim,    // aims or gathers strands from the scalp (Direction, Flow, Part): the whole branch by its first
            // strand, what grows on it carried as it came; on a parent it left alone (affect), its own
    Place,  // moves and turns all of them alike (Transform): its own turn, at the spot its parent went to
};
Riding ridingOf(const std::string& nodeType);

// The strands `which`, grown on parents that went from where `from` has them to where `to` does, put
// back on them by `riding`, into `points` (laid out as the sets are): `made` is what the node made of
// them where they were (`from` itself: only carried). Each starts at the spot it grew at, turned as its
// parent turned there (its root's turn, carried along it). On a parent that did not move, or on
// none, a strand of `from` comes as it is, to the bit.
void rideParents(const StrandLinks& links, const std::vector<std::uint32_t>& which, const StrandSet& from, const StrandSet& to,
                 const StrandSet& made, Riding riding, Vec3f* points);

}  // namespace groomlab
