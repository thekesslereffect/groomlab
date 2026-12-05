// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace groomlab {

// The add-node menu every host shows (Maya's Graph Editor, the app's node graph, Blender's node
// editor): its categories in the order a groom is built, each node type's category, its display
// label, a line on what it does and the words a search finds it by. operatorSpecsJson writes
// these into each spec ("category", "categoryTitle", "categoryOrder", "order", "label",
// "keywords", "hidden", "description", and "quick" for quickNodeTypes()' place), so no host keeps
// its own list.
//
// Each type gives its own (NodeInfo) where it registers (OperatorRegistry::registerType, in the
// operator's source file); the menu's order within a category is builtin_operators.inc's.
//
// The category here is the menu's. An operator's own category() is its role in a chain (where a
// preset's look starts: a source or grow node), written as the spec's "role".
struct NodeCategory {
    std::string id;     // "shape"
    std::string title;  // "Shape"
};

// The categories in menu order.
const std::vector<NodeCategory>& nodeCategories();
// A category id's place in nodeCategories() (its size for an id it does not list).
int nodeCategoryOrder(const std::string& id);

// What the add-node menu and the param panel show of a node type, given with its registration:
//   registry.registerType(op::kCurl, {"look", "Helical curls around each strand.", "coil wave helix"},
//                         [] { return std::make_unique<CurlOp>(); });
// A built-in type must give a category and a description (Graph.NodeCatalogIsEveryHostsAddNodeMenu).
struct NodeInfo {
    std::string category;     // a NodeCategory id ("look")
    std::string description;  // what it does, in a line: the top of its param panel, its search tooltip
    std::string keywords;     // words a search finds it by that its name does not say ("symmetry")
    std::string label;        // what every host shows ("Linked Groom"); empty: the type's words spaced
    bool hidden = false;      // not in the add-node menu: made by grouping or by a compound, or kept for saved grooms
};

// The Graph Editor bar's row of node buttons (every host's, beside Add Node): the types placed most
// often, in the order shown. A click adds one as the Add Node menu does (after the selected node);
// the menu keeps them too. Each button shows the type's glyph (ui_node_<Type>.svg, written by
// tools/make_icons.py) in its category's color. Each one's spec carries its place as "quick".
const std::vector<std::string>& quickNodeTypes();

// The registered type's info, or null for a type the registry does not know.
const NodeInfo* nodeInfo(const std::string& type);

// A type's place in the add-node menu: its line in builtin_operators.inc (a type registered
// elsewhere, a test's: after them all). Hosts sort by category order, then this.
int nodeMenuOrder(const std::string& type);

// The built-in types in builtin_operators.inc's order (the ones registered outside the core too).
const std::vector<std::string>& builtinNodeTypes();

// A type's display label: its info's, else its CamelCase spaced ("BlendNeighbors" -> "Blend
// Neighbors").
std::string nodeLabel(const std::string& type);
// A param's display label, every host's (Maya's and Blender's pretty): its camelCase as words, the
// first capitalized, the rest lower case but for words all in capitals ("guideRadius" -> "Guide
// radius", "rootUV" -> "Root UV"); underscores as spaces.
std::string paramLabel(const std::string& name);

// The Add Node search (every host's): what an entry is found by, each lower case: its type name,
// the label shown, its search keywords and category title, its params' names (as written and as
// labelled), its category and description, its params' descriptions.
struct NodeSearchWords {
    std::string name, label, keywords, params, about, details;
};
// An operator spec's words (operatorSpecsJson's form: "type", "label", "keywords",
// "categoryTitle", "description", "params").
NodeSearchWords nodeSearchWords(const std::string& specJson);
// Where an entry ranks for the search `text` (lower first): 0 its name or label starts with it,
// 1 either holds it (or the name holds it without spaces), then every word of it in its keywords
// (2), its params (3), its about (4), anywhere (5; the name counts for each); -1 no match. An empty
// search: 5.
int nodeSearchRank(const std::string& text, const NodeSearchWords& words);

// Find Command (every host's search over its commands, brushes and presets). How well `text`
// matches `query` (0: not at all): 3 where it starts with the query, 2.5 where a word in it does,
// 2 anywhere else in it, 1 holding the query's letters in order; a query of several words scores
// its worst word. An empty query: 1. Case is ignored.
double commandMatchScore(const std::string& query, const std::string& text);
struct CommandEntry {
    std::string label;   // "Export Alembic"
    std::string detail;  // what it does (its tooltip)
    bool brush = false;  // a brush (the rest: commands and presets)
};
constexpr std::size_t kCommandsShown = 12;
// The entries Find Command lists for `query`, by their index in `entries`: the best matches first
// (its label weighs 2, its detail 0.6; ties in list order), at most kCommandsShown. Nothing typed:
// the first 4 brushes, then the first 6 others.
std::vector<std::size_t> findCommandShown(const std::string& query, const std::vector<CommandEntry>& entries);

}  // namespace groomlab
