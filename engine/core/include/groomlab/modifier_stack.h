// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <optional>
#include <string>

namespace groomlab {

// An ordered view of the unbranched strand modifiers feeding Output. Empty action
// returns {rows, canAdd, partial}. An edit rechecks the current graph and returns
// {graph, selected} for the host to submit as a single undoable graph change.
// "move" places name at target's current screen row. Both must still be in the
// editable chain. Hosts ignore drops that leave the order unchanged.
std::string modifierStackJson(const std::string& graph, const std::string& action = {}, const std::string& name = {},
                              const std::string& type = {}, std::optional<double> groomSize = std::nullopt,
                              const std::string& target = {});

}  // namespace groomlab
