// SPDX-License-Identifier: Apache-2.0
#pragma once

// The groom library in Blender (docs/BLENDER.md "Groom library"): the core's (groom_library.h,
// groom_placing.h) over the protocol. No session is needed: the assets are files, and a groom being
// set down by hand is held here by its number until place_end.
//
// Points, directions and matrices are in the host's world, as the request's "space" says ({"upAxis",
// "metersPerUnit"}); a matrix is 4 rows of 4 for column vectors (Blender's Matrix), taking the
// asset's points (as get_scalp answers them) into the world.

#include <map>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>

namespace groomlab::helper {

class BlockReader;
struct Session;
struct Placing;  // library.cpp

struct LibraryState {
    LibraryState();
    ~LibraryState();
    std::map<int, std::unique_ptr<Placing>> placings;
    int next = 1;
};

// Why the hair of a groom that follows its asset in the library is not edited here ("": it may be).
std::string linkRefusal(const Session& s);

// library_list, library_save_begin..., place_begin, place_event, place_set, place_end (docs/BLENDER.md).
bool isLibraryCommand(const std::string& cmd);
nlohmann::json runLibraryCommand(const std::string& cmd, const nlohmann::json& args, BlockReader& blocks, LibraryState& state);

}  // namespace groomlab::helper
