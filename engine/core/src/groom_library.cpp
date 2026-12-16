// SPDX-License-Identifier: Apache-2.0
#include "groomlab/groom_library.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "groomlab/asset_files.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/paths.h"
#include "groomlab/texture.h"

namespace groomlab {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr int kFolderDepth = 4;  // folders inside a library folder looked into
constexpr const char* kPrevious = ".previous";
constexpr const char* kRemoved = ".removed";
constexpr const char* kSaving = ".saving_";

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trimmed(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    return first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

bool isFile(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

bool isFolder(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

std::string textOf(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()) : std::string();
}

// The file beside a groom file: <stem><suffix>.
fs::path beside(const fs::path& groomFile, const char* suffix) {
    return groomFile.parent_path() / fs::u8path(groomFile.stem().u8string() + suffix);
}
fs::path infoPath(const fs::path& groomFile) { return beside(groomFile, ".asset.json"); }
fs::path picturePath(const fs::path& groomFile) { return beside(groomFile, ".png"); }

fs::path fullPath(const std::string& path) {
    std::error_code ec;
    const fs::path full = fs::absolute(fs::u8path(path), ec);
    return (ec ? fs::u8path(path) : full).lexically_normal();
}

// Whether a groom file is in a folder of its own, as the library makes them.
bool inOwnFolder(const fs::path& groomFile) {
    return groomFile.parent_path().filename() == groomFile.stem() && isFile(infoPath(groomFile));
}

fs::path previousFolder(const fs::path& ownFolder) { return ownFolder.parent_path() / kPrevious / ownFolder.filename(); }

json readObject(const fs::path& p) {
    json out = json::parse(textOf(p), nullptr, false);
    return out.is_object() ? out : json::object();
}

std::string textField(const json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::vector<std::string> textList(const json& o, const char* key) {
    std::vector<std::string> out;
    const auto it = o.find(key);
    if (it == o.end() || !it->is_array()) return out;
    for (const json& v : *it) {
        if (v.is_string()) out.push_back(v.get<std::string>());
    }
    return out;
}

std::vector<std::string> keptTags(const std::vector<std::string>& tags) {
    std::set<std::string> out;
    for (const std::string& t : tags) {
        if (const std::string tag = lower(trimmed(t)); !tag.empty()) out.insert(tag);
    }
    return {out.begin(), out.end()};
}

void writeInfo(const fs::path& groomFile, const GroomAssetInfo& info, const std::vector<std::string>& grooms, const std::string& version) {
    json out = {{"groomlabAsset", 1}, {"name", info.name}, {"kind", info.kind == "scalp" ? "scalp" : "groom"},
                {"tags", keptTags(info.tags)}, {"grooms", grooms}};
    if (!version.empty()) out["version"] = version;
    writeGroomFileText(infoPath(groomFile).u8string(), out.dump(2) + "\n");
}

// A name for a save no other save has.
std::string newVersion() {
    std::random_device random;
    char text[17];
    std::snprintf(text, sizeof(text), "%08x%08x", static_cast<unsigned>(random()), static_cast<unsigned>(random()));
    return text;
}

// The asset's version: its last save's name with the file's size, so a file written over by another
// way than a save is newer too; for a file no save made, when it was written with its size.
std::string versionOf(const std::string& saved, const fs::path& file, std::int64_t written) {
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    return (saved.empty() ? "t" + std::to_string(written) : saved) + "-" + std::to_string(ec ? 0 : size);
}

// The user folder's library.json: {"folders": [...], "favorites": [...]}.
fs::path settingsPath() {
    const std::string dir = groomLibraryUserDir();
    return dir.empty() ? fs::path() : fs::u8path(dir) / "library.json";
}
json settings() {
    const fs::path p = settingsPath();
    return p.empty() ? json::object() : readObject(p);
}
void writeSettings(const json& s) {
    const fs::path p = settingsPath();
    if (p.empty()) throw std::runtime_error("no folder to keep the library's settings in (set GROOMLAB_USER_GROOMS)");
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    writeGroomFileText(p.u8string(), s.dump(2) + "\n");
}

bool holdsPath(const std::vector<std::string>& paths, const std::string& path) {
    return std::any_of(paths.begin(), paths.end(), [&](const std::string& p) { return samePathText(p, path); });
}

GroomAsset assetAt(const fs::path& file, const std::string& dir, const std::vector<std::string>& favorites) {
    GroomAsset a;
    a.path = file.generic_u8string();
    a.folder = dir;
    const json info = readObject(infoPath(file));
    a.name = trimmed(textField(info, "name"));
    if (a.name.empty()) a.name = file.stem().u8string();
    if (textField(info, "kind") == "scalp") a.kind = "scalp";
    a.tags = keptTags(textList(info, "tags"));
    a.grooms = textList(info, "grooms");
    if (isFile(picturePath(file))) a.picture = picturePath(file).generic_u8string();
    a.ownFolder = inOwnFolder(file);
    a.previous = a.ownFolder && isFile(previousFolder(file.parent_path()) / file.filename());
    a.favorite = holdsPath(favorites, a.path);
    std::error_code ec;
    const auto written = fs::last_write_time(file, ec);
    if (!ec) a.modified = static_cast<std::int64_t>(written.time_since_epoch().count());
    a.version = versionOf(textField(info, "version"), file, a.modified);
    return a;
}

void look(const fs::path& folder, int depth, const std::string& dir, const std::vector<std::string>& favorites, std::vector<GroomAsset>& out) {
    std::vector<fs::path> files, folders;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().u8string();
        if (name.empty() || name[0] == '.') continue;
        std::error_code one;
        if (it->is_directory(one)) {
            if (lower(name) != "groomlab") folders.push_back(it->path());
        } else if (lower(it->path().extension().u8string()) == ".groom") {
            files.push_back(it->path());
        }
    }
    for (const fs::path& f : files) out.push_back(assetAt(f, dir, favorites));
    if (depth >= kFolderDepth) return;
    for (const fs::path& f : folders) look(f, depth + 1, dir, favorites, out);
}

void moveFolder(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    ec.clear();
    fs::rename(from, to, ec);
    if (ec) {
        throw std::runtime_error("cannot move " + from.generic_u8string() + " to " + to.generic_u8string() + ": " + ec.message() +
                                 " (a file in it may be open in another program)");
    }
}

fs::path freeFolder(const fs::path& folder) {
    std::error_code ec;
    fs::path out = folder;
    for (int k = 2; fs::exists(out, ec); ++k) out = folder.parent_path() / fs::u8path(folder.filename().u8string() + "_" + std::to_string(k));
    return out;
}

// What a stored path of a groom is once its file lies in `into` (a copy, unless it lies in `keep`
// already), as stored from `base`; as it was, and said in `warnings`, when there is no such file.
std::string broughtFile(const GroomFile& where, const std::string& stored, const std::string& into, const std::string& base,
                        const std::string& keep, std::vector<std::string>* warnings) {
    if (trimmed(stored).empty()) return stored;
    const std::string full = resolveGroomPath(where, trimmed(stored));
    if (!keep.empty() && insideFolder(full, keep)) return pathFromGroomFolder(full, base);
    const std::string copy = fileThere(full) ? collectFile(full, into) : std::string();
    if (copy.empty() || !fileThere(copy)) {
        if (warnings) warnings->push_back(full + " is not there or could not be copied: the groom goes without it");
        return stored;
    }
    return base.empty() ? copy : pathFromGroomFolder(copy, base);
}

// One groom of the staged file made to stand alone.
void makeWhole(json& groom, const fs::path& file, std::vector<std::string>* warnings) {
    const std::string folder = file.parent_path().generic_u8string();
    const std::string files = (file.parent_path() / "groomlab" / file.stem() / "files").generic_u8string();
    GroomFile where;  // (how the file's relative paths resolve)
    where.directory = folder;
    where.searchPaths = textList(groom, "searchPaths");
    auto bring = [&](const std::string& stored) { return broughtFile(where, stored, files, folder, folder, warnings); };
    if (const auto graph = groom.find("graph"); graph != groom.end() && graph->is_object()) {
        bool changed = false;
        const std::string text = followGraphFiles(graph->dump(), bring, &changed);
        if (changed) *graph = json::parse(text);
    }
    if (const auto maps = groom.find("maps"); maps != groom.end() && maps->is_object()) {
        for (auto& [name, map] : maps->items()) {
            if (map.is_object() && !textField(map, "texture").empty()) map["texture"] = bring(textField(map, "texture"));
        }
    }
    // The scene it came from: where it is, its photos, its animation.
    for (const char* key : {"source", "searchPaths", "referencePhotos", "scalpCache", "guideCache", "driverCache", "simCaches", "link"}) groom.erase(key);
}

}  // namespace

// ---- Where assets are ----

std::string groomLibraryUserDir() {
    if (const std::optional<std::string> own = environmentVariable("GROOMLAB_USER_GROOMS"); own && !own->empty()) return *own;
#ifdef _WIN32
    const std::optional<std::string> home = environmentVariable("USERPROFILE");
#else
    const std::optional<std::string> home = environmentVariable("HOME");
#endif
    if (!home || home->empty()) return {};
    return (fs::u8path(*home) / "Documents" / "GroomLab" / "grooms").generic_u8string();
}

std::vector<std::string> groomLibraryFolders() { return textList(settings(), "folders"); }

void setGroomLibraryFolders(const std::vector<std::string>& folders) {
    std::vector<std::string> kept;
    for (const std::string& f : folders) {
        if (f.empty()) continue;
        const std::string full = fullPath(f).generic_u8string();
        if (!holdsPath(kept, full)) kept.push_back(full);
    }
    json s = settings();
    s["folders"] = kept;
    writeSettings(s);
}

std::vector<std::string> groomLibraryDirs() {
    std::vector<std::string> dirs;
    auto add = [&](const std::string& dir) {
        if (dir.empty()) return;
        const std::string full = fullPath(dir).generic_u8string();
        if (!holdsPath(dirs, full)) dirs.push_back(full);
    };
    add(groomLibraryUserDir());
    for (const std::string& f : groomLibraryFolders()) add(f);
    if (const std::optional<std::string> list = environmentVariable("GROOMLAB_LIBRARY_PATH")) {
#ifdef _WIN32
        const char separator = ';';
#else
        const char separator = ':';
#endif
        for (std::size_t at = 0; at <= list->size();) {
            const std::size_t end = std::min(list->find(separator, at), list->size());
            add(trimmed(list->substr(at, end - at)));
            at = end + 1;
        }
    }
    return dirs;
}

// ---- Looking ----

std::vector<GroomAsset> listGroomAssets(const std::vector<std::string>& dirs) {
    const std::vector<std::string> favorites = textList(settings(), "favorites");
    std::vector<GroomAsset> found;
    for (const std::string& dir : dirs) look(fs::u8path(dir), 0, dir, favorites, found);
    // A library folder inside another: its assets once.
    std::vector<GroomAsset> out;
    std::set<std::string> seen;
    for (GroomAsset& a : found) {
#ifdef _WIN32
        const std::string key = lower(a.path);
#else
        const std::string key = a.path;
#endif
        if (seen.insert(key).second) out.push_back(std::move(a));
    }
    return filterGroomAssets(std::move(out), {});
}

GroomAsset readGroomAsset(const std::string& path) {
    const fs::path file = fullPath(path);
    if (!isFile(file)) throw std::runtime_error("no groom file at " + file.generic_u8string());
    std::string dir;
    for (const std::string& d : groomLibraryDirs()) {
        if (insideFolder(file.generic_u8string(), d)) {
            dir = d;
            break;
        }
    }
    return assetAt(file, dir, textList(settings(), "favorites"));
}

std::vector<GroomAsset> filterGroomAssets(std::vector<GroomAsset> assets, const GroomAssetFilter& filter) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : lower(filter.text) + " ") {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            word += c;
        } else if (!word.empty()) {
            words.push_back(word);
            word.clear();
        }
    }
    auto passes = [&](const GroomAsset& a) {
        if (!filter.kind.empty() && a.kind != filter.kind) return false;
        if (filter.favorites && !a.favorite) return false;
        if (!filter.tag.empty() && std::find(a.tags.begin(), a.tags.end(), lower(filter.tag)) == a.tags.end()) return false;
        std::string text = lower(a.name);
        for (const std::string& t : a.tags) text += "\n" + t;
        for (const std::string& g : a.grooms) text += "\n" + lower(g);
        return std::all_of(words.begin(), words.end(), [&](const std::string& w) { return text.find(w) != std::string::npos; });
    };
    assets.erase(std::remove_if(assets.begin(), assets.end(), [&](const GroomAsset& a) { return !passes(a); }), assets.end());
    std::stable_sort(assets.begin(), assets.end(), [&](const GroomAsset& a, const GroomAsset& b) {
        if (filter.newestFirst && a.modified != b.modified) return a.modified > b.modified;
        const std::string la = lower(a.name), lb = lower(b.name);
        return la != lb ? la < lb : a.path < b.path;
    });
    return assets;
}

std::vector<std::string> groomAssetTags(const std::vector<GroomAsset>& assets) {
    std::map<std::string, int> uses;
    for (const GroomAsset& a : assets) {
        for (const std::string& t : a.tags) ++uses[t];
    }
    std::vector<std::string> out;
    for (const auto& [tag, count] : uses) out.push_back(tag);
    std::stable_sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) { return uses[a] > uses[b]; });
    return out;
}

std::vector<std::string> parseGroomAssetTags(const std::string& text) {
    std::vector<std::string> out;
    std::string tag;
    for (const char c : text + ",") {
        if (c == ',' || c == ';' || c == '\n') {
            out.push_back(tag);
            tag.clear();
        } else {
            tag += c;
        }
    }
    return keptTags(out);
}

// ---- Bringing in ----

void takeGroomFiles(GroomFile& file, const std::string& mapsDir, const std::string& filesDir, const std::string& base,
                    std::vector<std::string>* warnings) {
    GroomFile where;
    where.directory = file.directory;
    where.searchPaths = file.searchPaths;
    auto bring = [&](const std::string& stored) {
        return broughtFile(where, stored, isImagePath(trimmed(stored)) ? mapsDir : filesDir, base, {}, warnings);
    };
    bool changed = false;
    if (!trimmed(file.data.graphJson).empty()) {
        const std::string graph = followGraphFiles(file.data.graphJson, bring, &changed);
        if (changed) file.data.graphJson = graph;
    }
    for (auto& [name, map] : file.data.maps) {
        if (!map.texture.empty()) map.texture = bring(map.texture);
    }
    file.directory = base;
    file.source.clear();
    file.link.clear();
    file.searchPaths.clear();
    file.referencePhotos.clear();
    file.scalpCache = {};
    file.guideCache = {};
    file.driverCache = {};
    file.simCaches.clear();
    file.cardBake = {};
}

// ---- Saving ----

std::string beginGroomAssetSave(const std::string& name, const std::string& dir, const std::string& over) {
    fs::path library;
    std::string stem;
    if (!over.empty()) {
        const fs::path file = fullPath(over);
        if (!isFile(file) || !inOwnFolder(file)) {
            throw std::runtime_error(file.generic_u8string() + " was put in the library by hand: save the groom as a new asset");
        }
        library = file.parent_path().parent_path();
        stem = file.stem().u8string();
    } else {
        if (trimmed(name).empty()) throw std::runtime_error("give the asset a name");
        const std::string folder = dir.empty() ? groomLibraryUserDir() : dir;
        if (folder.empty()) throw std::runtime_error("no library folder to save in (set GROOMLAB_USER_GROOMS)");
        library = fullPath(folder);
        // (The files are named once and for all here: a name taken, or kept by a version removed or
        // replaced, gives a free one; the name shown is the one typed.)
        stem = freeFolder(library / fs::u8path(fileSafeName(trimmed(name)))).filename().u8string();
    }
    std::random_device random;
    const fs::path staging = library / fs::u8path(kSaving + stem + "_" + std::to_string(random()));
    std::error_code ec;
    fs::create_directories(staging, ec);
    if (ec || !isFolder(staging)) throw std::runtime_error("cannot write in the library folder " + library.generic_u8string() + ": " + ec.message());
    return (staging / fs::u8path(stem + ".groom")).generic_u8string();
}

std::string groomAssetPicturePath(const std::string& groomFile) { return picturePath(fullPath(groomFile)).generic_u8string(); }

void cancelGroomAssetSave(const std::string& staged) {
    const fs::path folder = fullPath(staged).parent_path();
    if (folder.filename().u8string().rfind(kSaving, 0) != 0) return;  // (never an asset's own folder)
    std::error_code ec;
    fs::remove_all(folder, ec);
}

GroomAsset finishGroomAssetSave(const std::string& staged, const GroomAssetInfo& info, const std::string& over, std::vector<std::string>* warnings) {
    const fs::path file = fullPath(staged);
    const fs::path staging = file.parent_path();
    if (staging.filename().u8string().rfind(kSaving, 0) != 0) throw std::runtime_error(file.generic_u8string() + " is not a save in progress");
    try {
        const fs::path home = staging.parent_path() / file.stem();
        const fs::path homeFile = home / file.filename();
        json root = json::parse(textOf(file), nullptr, false);
        if (!root.is_object() || root.value("format", std::string()) != "groomlab.groom") {
            throw std::runtime_error("the groom was not written: " + file.generic_u8string() + " is not a groom file");
        }
        std::vector<std::string> names{textField(root, "name")};
        makeWhole(root, file, warnings);
        if (const auto others = root.find("grooms"); others != root.end() && others->is_array()) {
            for (json& g : *others) {
                names.push_back(textField(g, "name"));
                makeWhole(g, file, warnings);
            }
        }
        writeGroomFileText(file.u8string(), root.dump());
        // Its guides follow its scalp wherever the groom is brought (groom_transfer.h).
        const std::vector<GroomFile> grooms = readGroomFiles(file.u8string());
        bool bound = false;
        for (std::size_t i = 0; i < grooms.size(); ++i) {
            const GroomData& d = grooms[i].data;
            if (!d.scalp || d.hierarchyJson.empty()) continue;
            const std::string text = boundHierarchyJson(d.hierarchyJson, *d.scalp);
            if (text == d.hierarchyJson) continue;
            (i == 0 ? root : root["grooms"][i - 1])["hierarchy"] = json::parse(text);
            bound = true;
        }
        if (bound) writeGroomFileText(file.u8string(), root.dump());
        std::error_code ec;
        fs::remove_all(staging / "groomlab" / file.stem() / "caches", ec);  // (the simulation's bakes: the scene's)

        GroomAssetInfo kept = info;
        kept.name = trimmed(kept.name);
        if (!over.empty()) {
            if (!samePathText(homeFile.generic_u8string(), fullPath(over).generic_u8string())) {
                throw std::runtime_error("the save was begun for another asset than " + over);
            }
            const GroomAsset was = assetAt(homeFile, {}, {});
            if (kept.name.empty()) kept.name = was.name;
            if (kept.tags.empty()) kept.tags = was.tags;
            if (!isFile(picturePath(file)) && !was.picture.empty()) fs::copy_file(picturePath(homeFile), picturePath(file), ec);
        }
        if (kept.name.empty()) throw std::runtime_error("give the asset a name");
        writeInfo(file, kept, names, newVersion());

        if (over.empty()) {
            if (fs::exists(home, ec)) throw std::runtime_error("an asset named " + file.stem().u8string() + " was just saved there: save again");
            moveFolder(staging, home);
        } else {
            // The asset there out of the way, the new one in, then the old one is the previous version.
            const fs::path aside = freeFolder(staging.parent_path() / fs::u8path(std::string(kSaving) + "was_" + file.stem().u8string()));
            moveFolder(home, aside);
            try {
                moveFolder(staging, home);
            } catch (const std::exception&) {
                fs::rename(aside, home, ec);
                throw;
            }
            const fs::path previous = previousFolder(home);
            fs::remove_all(previous, ec);
            fs::create_directories(previous.parent_path(), ec);
            ec.clear();
            fs::rename(aside, previous, ec);
            if (ec && warnings) warnings->push_back("the version before is in " + aside.generic_u8string() + ": " + ec.message());
        }
        return readGroomAsset(homeFile.generic_u8string());
    } catch (const std::exception&) {
        cancelGroomAssetSave(staged);
        throw;
    }
}

// ---- Changing ----

GroomAsset editGroomAsset(const std::string& path, const std::string& name, const std::vector<std::string>& tags) {
    const GroomAsset was = readGroomAsset(path);
    if (trimmed(name).empty()) throw std::runtime_error("give the asset a name");
    const fs::path file = fs::u8path(was.path);
    writeInfo(file, {trimmed(name), was.kind, tags}, was.grooms, textField(readObject(infoPath(file)), "version"));
    return readGroomAsset(path);
}

void setGroomAssetFavorite(const std::string& path, bool favorite) {
    const std::string full = fullPath(path).generic_u8string();
    json s = settings();
    std::vector<std::string> kept;
    for (const std::string& f : textList(s, "favorites")) {
        if (!samePathText(f, full)) kept.push_back(f);
    }
    if (favorite) kept.push_back(full);
    s["favorites"] = kept;
    writeSettings(s);
}

GroomAsset restorePreviousGroomAsset(const std::string& path) {
    const GroomAsset now = readGroomAsset(path);
    if (!now.previous) throw std::runtime_error(now.name + " has no previous version");
    const fs::path home = fs::u8path(now.path).parent_path();
    const fs::path previous = previousFolder(home);
    const fs::path aside = freeFolder(home.parent_path() / fs::u8path(std::string(kSaving) + "was_" + home.filename().u8string()));
    moveFolder(home, aside);
    try {
        moveFolder(previous, home);
    } catch (const std::exception&) {
        std::error_code ec;
        fs::rename(aside, home, ec);
        throw;
    }
    moveFolder(aside, previous);
    return readGroomAsset(path);
}

std::string removeGroomAsset(const std::string& path) {
    const GroomAsset asset = readGroomAsset(path);
    const fs::path file = fs::u8path(asset.path);
    const fs::path parent = asset.ownFolder ? file.parent_path().parent_path() : file.parent_path();
    const fs::path to = freeFolder(parent / kRemoved / file.stem());
    if (asset.ownFolder) {
        moveFolder(file.parent_path(), to);
        // Its previous version goes with it: a new asset of the name must not find it as its own.
        std::error_code ec;
        if (const fs::path previous = previousFolder(file.parent_path()); isFolder(previous)) fs::rename(previous, to / "previous", ec);
    } else {
        moveFolder(file, to / file.filename());
        std::error_code ec;
        for (const fs::path& p : {infoPath(file), picturePath(file)}) {
            if (isFile(p)) fs::rename(p, to / p.filename(), ec);
        }
        if (const fs::path owned = file.parent_path() / "groomlab" / file.stem(); isFolder(owned)) {
            fs::create_directories(to / "groomlab", ec);
            fs::rename(owned, to / "groomlab" / file.stem(), ec);
        }
    }
    if (asset.favorite) setGroomAssetFavorite(asset.path, false);
    return to.generic_u8string();
}

// ---- Bringing in ----

std::vector<int> sharedGroomScalps(const std::vector<GroomFile>& grooms) {
    auto same = [](const MeshPtr& a, const MeshPtr& b) {
        if (a == b) return true;
        if (!a || !b || a->points().size() != b->points().size() || a->triangles() != b->triangles()) return false;
        for (std::size_t i = 0; i < a->points().size(); ++i) {
            const Vec3f &p = a->points()[i], &q = b->points()[i];
            if (p.x != q.x || p.y != q.y || p.z != q.z) return false;
        }
        return true;
    };
    std::vector<int> out;
    for (std::size_t i = 0; i < grooms.size(); ++i) {
        int first = static_cast<int>(i);
        for (std::size_t j = 0; j < i; ++j) {
            if (out[j] == static_cast<int>(j) && same(grooms[j].data.scalp, grooms[i].data.scalp)) {
                first = static_cast<int>(j);
                break;
            }
        }
        out.push_back(first);
    }
    return out;
}

std::string groomAssetPlacement(bool sameFaces, const Vec3f& fromLo, const Vec3f& fromHi, const Vec3f& toLo, const Vec3f& toHi) {
    if (sameFaces) return "same";
    const Vec3f from = fromHi - fromLo, to = toHi - toLo;
    const float fromSize = from.length(), toSize = to.length();
    if (!(fromSize > 0.0f) || !(toSize > 0.0f)) return "markers";
    // How much bigger the new mesh is along each axis: about the same on all of them when it is the
    // same sort of thing. An axis both are flat along says nothing.
    float least = std::numeric_limits<float>::max(), most = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const float a = (k == 0 ? from.x : k == 1 ? from.y : from.z) / fromSize, b = (k == 0 ? to.x : k == 1 ? to.y : to.z) / toSize;
        if (a < 0.02f && b < 0.02f) continue;
        const float ratio = std::max(b, 0.001f) / std::max(a, 0.001f);
        least = std::min(least, ratio);
        most = std::max(most, ratio);
    }
    return most <= 1.6f * least ? "bounds" : "markers";
}

// ---- The picture ----

std::vector<GroomAssetLight> groomAssetLights() {
    // (The one from behind is weak: the scalp shadows no hair, so it comes through the head, and a
    // strong one shows as bands on short fur.)
    return {{-35.0f, -35.0f, 1.4f}, {-5.0f, 50.0f, 0.6f}, {-100.0f, 0.0f, 1.0f}, {-150.0f, 25.0f, 0.6f}};
}

GroomAssetView groomAssetView(const Vec3f& hairLo, const Vec3f& hairHi, const Vec3f& scalpLo, const Vec3f& scalpHi, const std::string& upAxis,
                              float fov) {
    const bool zUp = upAxis == "Z" || upAxis == "z";
    const bool hair = hairLo.x <= hairHi.x && hairLo.y <= hairHi.y && hairLo.z <= hairHi.z;
    const Vec3f lo = hair ? hairLo : scalpLo, hi = hair ? hairHi : scalpHi;
    const Vec3f up = zUp ? Vec3f{0, 0, 1} : Vec3f{0, 1, 0};
    Vec3f side = zUp ? Vec3f{0, -1, 0} : Vec3f{0, 0, 1};  // the front
    const Vec3f target = (lo + hi) * 0.5f;
    const float radius = (hi - lo).length() * 0.5f, scalpRadius = (scalpHi - scalpLo).length() * 0.5f;
    const float widest = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}) * 0.5f;
    const bool patch = hair && radius < 0.6f * scalpRadius;
    if (patch) {
        Vec3f off = target - (scalpLo + scalpHi) * 0.5f;
        off = off - up * off.dot(up);
        if (off.length() > 0.2f * scalpRadius) side = off.normalized();
    }
    constexpr float kDegree = 3.14159265f / 180.0f;
    const Vec3f level = rotateAxisAngle(side, up, (patch ? 15.0f : 35.0f) * kDegree);
    const float lift = 12.0f * kDegree;
    const Vec3f away = level * std::cos(lift) + up * std::sin(lift);
    // (Hair is round: the box's longest side with a margin, its corners empty; a patch with some skin round it.)
    const float ball = std::max(widest, 1e-4f * std::max(scalpRadius, 1e-3f)) * (patch ? 1.6f : 1.12f);
    return {target + away * (ball / std::sin(std::clamp(fov, 1.0f, 170.0f) * 0.5f * kDegree)), target, up};
}

}  // namespace groomlab
