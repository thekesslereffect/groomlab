// SPDX-License-Identifier: Apache-2.0
#include "groomlab/param_conditions.h"

#include "groomlab/graph.h"
#include "groomlab/instances.h"
#include "groomlab/operators.h"
#include "groomlab/scale_placement.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>

namespace groomlab {

std::string conditionText(const nlohmann::json& value) {
    if (value.is_boolean()) return value.get<bool>() ? "true" : "false";
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_float()) {
        const double d = value.get<double>();
        if (std::isfinite(d) && d == std::floor(d) && std::abs(d) < 9.0e15) {
            return std::to_string(static_cast<std::int64_t>(d));
        }
    }
    return value.dump();
}

bool conditionHolds(const nlohmann::json& condition, const nlohmann::json& value) {
    if (!condition.is_object()) return true;
    const auto param = condition.find("param");
    if (param == condition.end() || !param->is_string() || param->get<std::string>().empty()) return true;
    const auto above = condition.find("above");
    if (above != condition.end() && above->is_number()) {
        if (value.is_object()) return true;  // (a map: it varies, so what it shows for shows)
        const double v = value.is_number() ? value.get<double>() : value.is_boolean() ? (value.get<bool>() ? 1.0 : 0.0) : 0.0;
        return v > above->get<double>();
    }
    const auto names = condition.find("names");
    if (names != condition.end() && names->is_number()) {
        return value.is_string() && static_cast<double>(instancePrototypeNames(value.get<std::string>()).size()) >= names->get<double>();
    }
    const std::string text = conditionText(value);
    const auto in = condition.find("in");
    if (in == condition.end() || !in->is_array()) return false;
    for (const nlohmann::json& v : *in) {
        if (v.is_string() && v.get<std::string>() == text) return true;
    }
    return false;
}

bool paramInVersion(const nlohmann::json& spec, int nodeVersion) {
    if (!spec.is_object()) return true;
    const auto added = spec.find("addedIn");
    if (added != spec.end() && added->is_number() && added->get<int>() > nodeVersion) return false;
    const auto retired = spec.find("retiredIn");
    return retired == spec.end() || !retired->is_number() || retired->get<int>() > nodeVersion;
}

std::vector<std::string> paramSections(const nlohmann::json& params) {
    std::vector<std::string> groups;
    auto advanced = [](const nlohmann::json& p) {
        return p.value("advanced", false) || p.value("group", std::string()) == kAdvancedSection;
    };
    if (params.is_array()) {
        for (const nlohmann::json& p : params) {
            if (!p.is_object() || advanced(p)) continue;
            const std::string group = p.value("group", std::string());
            if (!group.empty() && std::find(groups.begin(), groups.end(), group) == groups.end()) groups.push_back(group);
        }
    }
    // A group marked "groupShown" (a compound's params shown from a node inside) is headed alone too.
    bool shown = false;
    if (params.is_array()) {
        for (const nlohmann::json& p : params) shown = shown || (p.is_object() && p.value("groupShown", false) && !p.value("group", std::string()).empty());
    }
    const bool headed = groups.size() >= 2 || shown;
    std::vector<std::string> out;
    if (!params.is_array()) return out;
    for (const nlohmann::json& p : params) {
        if (!p.is_object()) {
            out.emplace_back();
            continue;
        }
        out.push_back(advanced(p) ? std::string(kAdvancedSection) : headed ? p.value("group", std::string()) : std::string());
    }
    return out;
}

std::vector<std::string> paramSectionOrder(const nlohmann::json& params) {
    const std::vector<std::string> of = paramSections(params);
    std::vector<std::string> last;  // the groups shown after Advanced
    std::vector<std::string> held;  // the sections holding a row
    if (params.is_array()) {
        for (std::size_t i = 0; i < params.size() && i < of.size(); ++i) {
            const nlohmann::json& p = params[i];
            if (!p.is_object()) continue;
            if (p.value("groupLast", false) && !of[i].empty() && of[i] != kAdvancedSection &&
                std::find(last.begin(), last.end(), of[i]) == last.end()) {
                last.push_back(of[i]);
            }
            if (!p.value("stored", false) && std::find(held.begin(), held.end(), of[i]) == held.end()) held.push_back(of[i]);
        }
    }
    auto isHeld = [&](const std::string& s) { return std::find(held.begin(), held.end(), s) != held.end(); };
    auto isLast = [&](const std::string& s) { return std::find(last.begin(), last.end(), s) != last.end(); };
    std::vector<std::string> out;
    if (isHeld("")) out.emplace_back();
    for (const std::string& s : of) {
        if (s.empty() || s == kAdvancedSection || isLast(s) || !isHeld(s)) continue;
        if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    }
    if (isHeld(kAdvancedSection)) out.emplace_back(kAdvancedSection);
    for (const std::string& s : last) {
        if (isHeld(s)) out.push_back(s);
    }
    return out;
}

bool paramShown(const nlohmann::json& params, const std::string& name, const std::function<nlohmann::json(const std::string&)>& valueOf) {
    auto specOf = [&](const std::string& n) -> const nlohmann::json* {
        if (!params.is_array()) return nullptr;
        for (const nlohmann::json& p : params) {
            if (p.is_object() && p.value("name", std::string()) == n) return &p;
        }
        return nullptr;
    };
    std::vector<std::string> seen;
    const nlohmann::json* spec = specOf(name);
    while (spec) {
        const nlohmann::json condition = spec->value("showWhen", nlohmann::json());
        const std::string on = condition.is_object() ? condition.value("param", std::string()) : std::string();
        if (on.empty()) return true;
        if (!conditionHolds(condition, valueOf(on))) return false;
        // A second condition ("and"): its param holds one of its values too.
        const nlohmann::json also = condition.value("and", nlohmann::json());
        if (also.is_object() && !also.value("param", std::string()).empty() &&
            !conditionHolds(also, valueOf(also.value("param", std::string())))) {
            return false;
        }
        seen.push_back(spec->value("name", std::string()));
        spec = specOf(on);
        if (spec && std::find(seen.begin(), seen.end(), spec->value("name", std::string())) != seen.end()) return true;
    }
    return true;
}

std::string paramListLabel(const nlohmann::json& spec, const nlohmann::json& value) {
    if (!spec.is_object() || !value.is_string()) return {};
    const auto from = spec.find("labelFrom");
    if (from == spec.end() || !from->is_object()) return {};
    const auto index = from->find("index");
    if (index == from->end() || !index->is_number_integer() || index->get<std::int64_t>() < 0) return {};
    const std::vector<std::string> names = instancePrototypeNames(value.get<std::string>());
    const auto i = static_cast<std::size_t>(index->get<std::int64_t>());
    if (i >= names.size()) return {};
    std::string name = names[i];
    const std::string builtIn = "groomlab:";
    if (name.compare(0, builtIn.size(), builtIn) == 0) name.erase(0, builtIn.size());
    return name;
}

namespace {

// A ToMesh node's UDIM settings: its mode, how many attributes it orders them by, and the most it may.
struct UdimRows {
    bool udim = false;
    std::int64_t shown = 2, most = 0;
};

UdimRows udimRows(const nlohmann::json& params) {
    UdimRows r;
    const std::unique_ptr<Operator> defaults = OperatorRegistry::instance().create(op::kToMesh);
    while (defaults->params().has("udimBy" + std::to_string(r.most + 1))) ++r.most;
    const nlohmann::json p = params.is_object() ? params : nlohmann::json::object();
    const auto mode = p.find("uvMode");
    r.udim = (mode != p.end() && mode->is_string() ? mode->get<std::string>() : defaults->params().getString("uvMode")) == "udim";
    const auto shown = p.find("udimAttributes");
    r.shown = shown != p.end() && shown->is_number() ? static_cast<std::int64_t>(shown->get<double>()) : defaults->params().getInt("udimAttributes");
    return r;
}

}  // namespace

std::vector<std::string> nodeParamStates(const std::string& type, const nlohmann::json& params) {
    std::vector<std::string> out;
    if (type == op::kScales) {
        const auto placed = params.is_object() ? params.find("placed") : params.end();
        if (params.is_object() && placed != params.end() && placed->is_string() && !placedScalesFromJson(placed->get<std::string>()).empty()) {
            out.emplace_back("scales.placed");
        }
    } else if (type == op::kToMesh) {
        const UdimRows r = udimRows(params);
        if (r.udim) {
            out.emplace_back("mesh.udim");
            if (r.shown >= r.most) out.emplace_back("mesh.udimFull");
        }
    }
    return out;
}

int addedUdimAttributes(const nlohmann::json& params) {
    const UdimRows r = udimRows(params);
    return r.shown >= r.most ? 0 : static_cast<int>(std::max<std::int64_t>(r.shown, 0) + 1);
}

}  // namespace groomlab
