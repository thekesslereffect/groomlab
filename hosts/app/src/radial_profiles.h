// SPDX-License-Identifier: Apache-2.0
#pragma once

// The radial menu's profiles and the Radial Editor's server, for the app: engine/ui/radial_profiles.py
// in C++ (Maya's), the same files and the same API, so a profile made in one host shows in the other.
// Keep the two in step.
//
// A profile is one radial menu a person made (marking_menu.json's radialMenu, edited in the Radial
// Editor): %APPDATA%/GroomLab/radial_menus/<name>.json ({"groomlabRadialProfile": 1, "name",
// "radialMenu"}; macOS ~/Library/Application Support/GroomLab, Linux ~/.config/GroomLab;
// GROOMLAB_RADIAL_MENUS moves it). "Default" is the shipped menu, read-only; active.json names the
// one the radial menu shows (a missing or broken one: Default).
//
// The editor (engine/ui/radial_editor, embedded as :/groomlab/ui/radial_editor/) is served on
// 127.0.0.1 under a random token and opened in the web browser (the app's Qt has no web engine):
//
//     auto* server = new radial::EditorServer(radial::editorCatalog(), window);
//     server->start();
//     QDesktopServices::openUrl(server->url());

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QUrl>

#include <nlohmann/json.hpp>

class QTcpServer;
class QTcpSocket;
class QUrlQuery;

namespace groomlab::app::radial {

using json = nlohmann::json;

inline constexpr const char* kDefault = "Default";
inline constexpr int kMaxName = 48;

// A refused operation (a name taken or not allowed, no such profile, not a radial menu): its
// what() says why, in the editor's words.
struct Problem : std::runtime_error {
    using std::runtime_error::runtime_error;
};

QString folder();
QString nameProblem(const QString& name);  // why it can't name a new profile; "" it can
struct Profile {
    QString name;
    bool builtin = false;  // Default
};
std::vector<Profile> profiles();  // Default first, then the files', by name
QString active();                 // the one shown: Default when the one named is gone
QString setActive(const QString& name);
json load(const QString& name, const json& shipped);  // Default: `shipped`
QString save(const QString& name, const json& menu, bool create = false);
QString rename(const QString& from, const QString& to);
void remove(const QString& name);
// An imported file's (name, radialMenu): an exported profile, a bare radialMenu or a marking_menu.json.
std::pair<QString, json> importText(const QByteArray& text, const QString& fallbackName);
QString freeName(const QString& name);  // name, or "name 2" ... the first not taken
// The radialMenu the radial menu shows: the active profile's, else `shipped` (a broken file too).
json radialMenu(const json& shipped);

// One call of the editor's API (route "profiles" or "menu"): the status and the JSON answered.
std::pair<int, json> api(const QString& method, const QString& route, const QUrlQuery& query, const json& body,
                         const json& shipped);

// What the editor lists: the tools, the settings' names, the actions and choices, the settings the
// menu can switch, the icons and the tools' colors.
json editorCatalog();

class EditorServer : public QObject {
    Q_OBJECT
public:
    EditorServer(json catalog, json shipped, QObject* parent = nullptr);
    bool start();  // listening on 127.0.0.1 (a free port)
    QUrl url() const;  // http://127.0.0.1:PORT/TOKEN/ (empty before start)
    // Answers one request (the method, the path with its query, its Host header and body) as the
    // socket does: the status, the content type and the bytes. For the tests too.
    struct Reply {
        int status = 200;
        QByteArray type, body;
    };
    Reply answer(const QByteArray& method, const QByteArray& target, const QByteArray& host, const QByteArray& body);

signals:
    void changed();  // a profile was saved, picked, renamed, deleted or imported

private:
    void read(QTcpSocket* socket);
    json catalog_, shipped_;
    QByteArray token_;
    QTcpServer* server_ = nullptr;
    QHash<QTcpSocket*, QByteArray> pending_;
};

}  // namespace groomlab::app::radial
