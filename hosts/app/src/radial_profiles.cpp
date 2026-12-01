// SPDX-License-Identifier: Apache-2.0
#include "radial_profiles.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>

#include "definitions.h"
#include "groomlab/brush_catalog.h"
#include "theme.h"

namespace groomlab::app::radial {

namespace {

json readJson(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) throw Problem(("Can't read " + path).toStdString());
    return json::parse(f.readAll().toStdString());  // (json::parse_error on a broken file)
}

void writeJson(const QString& path, const json& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) throw Problem(("Can't write " + path).toStdString());
    const std::string text = data.dump(2) + "\n";
    f.write(text.data(), static_cast<qint64>(text.size()));
    if (!f.commit()) throw Problem(("Can't write " + path).toStdString());
}

QString pathOf(const QString& name) { return QDir(folder()).filePath(name + QStringLiteral(".json")); }
bool isDefault(const QString& name) { return name.trimmed().compare(QLatin1String(kDefault), Qt::CaseInsensitive) == 0; }
bool validMenu(const json& menu) { return menu.is_object() && menu.contains("items") && menu.at("items").is_array(); }

const json* menuOf(const json& data) {
    if (data.is_object() && data.contains("radialMenu") && validMenu(data.at("radialMenu"))) return &data.at("radialMenu");
    if (validMenu(data)) return &data;
    return nullptr;
}

QStringList names() {
    QStringList out;
    const QDir dir(folder());
    for (const QString& file : dir.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        const QString name = file.left(file.size() - 5);
        if (file.compare(QLatin1String("active.json"), Qt::CaseInsensitive) != 0 && nameProblem(name).isEmpty()) out << name;
    }
    std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    return out;
}

QString find(const QString& name) {
    for (const QString& n : names())
        if (n.compare(name.trimmed(), Qt::CaseInsensitive) == 0) return n;
    return {};
}

QString activeFile() {
    try {
        const json data = readJson(QDir(folder()).filePath(QStringLiteral("active.json")));
        if (data.is_object() && data.value("active", json()).is_string()) return QString::fromStdString(data.at("active").get<std::string>());
    } catch (const std::exception&) {
    }
    return QString::fromLatin1(kDefault);
}

json document(const QString& name, const json& menu) {
    return json{{"groomlabRadialProfile", 1}, {"name", name.toStdString()}, {"radialMenu", menu}};
}

json listing() {
    json list = json::array();
    for (const Profile& p : profiles()) list.push_back({{"name", p.name.toStdString()}, {"builtin", p.builtin}});
    return list;
}

QString missing(const QString& name) { return QStringLiteral("No radial menu profile named %1").arg(name); }

}  // namespace

QString folder() {
    const QString env = qEnvironmentVariable("GROOMLAB_RADIAL_MENUS");
    if (!env.isEmpty()) return env;
#if defined(Q_OS_WIN)
    QString base = qEnvironmentVariable("APPDATA");
    if (base.isEmpty()) base = QDir::homePath();
#elif defined(Q_OS_MACOS)
    const QString base = QDir::homePath() + QStringLiteral("/Library/Application Support");
#else
    QString base = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.config");
#endif
    return QDir(base).filePath(QStringLiteral("GroomLab/radial_menus"));
}

QString nameProblem(const QString& raw) {
    const QString name = raw.trimmed();
    if (name.isEmpty()) return QStringLiteral("Give the profile a name");
    if (name.size() > kMaxName) return QStringLiteral("Keep the name under %1 characters").arg(kMaxName);
    static const QRegularExpression bad(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    if (bad.match(name).hasMatch() || name.startsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char('.')))
        return QStringLiteral("A name can't hold \\ / : * ? \" < > | or start or end with a dot");
    if (isDefault(name) || name.compare(QLatin1String("active"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("\"%1\" is taken by GroomLab").arg(name);
    return {};
}

std::vector<Profile> profiles() {
    std::vector<Profile> out{{QString::fromLatin1(kDefault), true}};
    for (const QString& n : names()) out.push_back({n, false});
    return out;
}

QString active() {
    const QString found = find(activeFile());
    return found.isEmpty() ? QString::fromLatin1(kDefault) : found;
}

QString setActive(const QString& name) {
    const QString found = isDefault(name) ? QString::fromLatin1(kDefault) : find(name);
    if (found.isEmpty()) throw Problem(missing(name).toStdString());
    writeJson(QDir(folder()).filePath(QStringLiteral("active.json")), json{{"active", found.toStdString()}});
    return found;
}

json load(const QString& name, const json& shipped) {
    if (isDefault(name)) return shipped;
    const QString found = find(name);
    if (found.isEmpty()) throw Problem(missing(name).toStdString());
    json data;
    try {
        data = readJson(pathOf(found));
    } catch (const json::exception&) {
        throw Problem((pathOf(found) + QStringLiteral(" is not a radial menu profile")).toStdString());
    }
    const json* menu = menuOf(data);
    if (!menu) throw Problem((pathOf(found) + QStringLiteral(" is not a radial menu profile")).toStdString());
    return *menu;
}

QString save(const QString& name, const json& menu, bool create) {
    if (!validMenu(menu)) throw Problem("Not a radial menu (it has no items)");
    QString found = find(name);
    if (found.isEmpty() || create) {
        QString problem = nameProblem(name);
        if (problem.isEmpty() && !found.isEmpty()) problem = QStringLiteral("A profile named \"%1\" is here already").arg(found);
        if (!problem.isEmpty()) throw Problem(problem.toStdString());
        found = name.trimmed();
    }
    writeJson(pathOf(found), document(found, menu));
    return found;
}

QString rename(const QString& from, const QString& rawTo) {
    const QString found = find(from);
    if (found.isEmpty()) throw Problem(missing(from).toStdString());
    const QString to = rawTo.trimmed();
    const QString taken = find(to);
    QString problem = nameProblem(to);
    if (problem.isEmpty() && !taken.isEmpty() && taken != found) problem = QStringLiteral("A profile named \"%1\" is here already").arg(taken);
    if (!problem.isEmpty()) throw Problem(problem.toStdString());
    const json menu = load(found, json());
    const bool wasActive = active() == found;
    writeJson(pathOf(to), document(to, menu));
    if (to != found) QFile::remove(pathOf(found));
    if (wasActive) setActive(to);
    return to;
}

void remove(const QString& name) {
    const QString found = find(name);
    if (found.isEmpty()) throw Problem(missing(name).toStdString());
    const bool wasActive = active() == found;
    QFile::remove(pathOf(found));
    if (wasActive) setActive(QString::fromLatin1(kDefault));
}

std::pair<QString, json> importText(const QByteArray& text, const QString& fallbackName) {
    json data;
    try {
        data = json::parse(text.toStdString());
    } catch (const json::exception& e) {
        throw Problem(std::string("Not JSON: ") + e.what());
    }
    const json* menu = menuOf(data);
    if (!menu) throw Problem("No radial menu in it (no radialMenu with items)");
    QString name;
    if (data.is_object() && data.value("name", json()).is_string()) name = QString::fromStdString(data.at("name").get<std::string>()).trimmed();
    return {name.isEmpty() ? fallbackName : name, *menu};
}

QString freeName(const QString& name) {
    QString base = name.trimmed().left(kMaxName - 4);
    if (base.isEmpty() || !nameProblem(base).isEmpty()) base = QStringLiteral("Profile");
    QString out = base;
    for (int k = 2; !find(out).isEmpty(); ++k) out = QStringLiteral("%1 %2").arg(base).arg(k);
    return out;
}

json radialMenu(const json& shipped) {
    const QString name = active();
    if (isDefault(name)) return shipped;
    try {
        return load(name, shipped);
    } catch (const std::exception&) {
        return shipped;
    }
}

std::pair<int, json> api(const QString& method, const QString& route, const QUrlQuery& query, const json& body, const json& shipped) {
    auto text = [&body](const char* key) {
        const json v = body.is_object() ? body.value(key, json()) : json();
        return v.is_string() ? QString::fromStdString(v.get<std::string>()) : QString();
    };
    auto flag = [&body](const char* key) { return body.is_object() && body.value(key, json(false)).is_boolean() && body.at(key).get<bool>(); };
    try {
        if (route == QLatin1String("profiles") && method == QLatin1String("GET"))
            return {200, {{"profiles", listing()}, {"active", active().toStdString()}, {"folder", folder().toStdString()}}};
        if (route == QLatin1String("menu") && method == QLatin1String("GET")) {
            const QString want = query.hasQueryItem(QStringLiteral("profile")) ? query.queryItemValue(QStringLiteral("profile"), QUrl::FullyDecoded) : active();
            const QString found = isDefault(want) ? QString() : find(want);
            try {
                return {200, {{"profile", (found.isEmpty() ? QString::fromLatin1(kDefault) : found).toStdString()},
                              {"builtin", found.isEmpty()}, {"radialMenu", load(want, shipped)}}};
            } catch (const Problem& e) {
                return {404, {{"error", e.what()}}};
            }
        }
        if (route == QLatin1String("menu") && method == QLatin1String("POST")) {
            if (isDefault(text("profile"))) return {400, {{"error", "Default is GroomLab's own menu: save it as a new profile"}}};
            const QString saved = save(text("profile"), body.value("radialMenu", json()), flag("create"));
            if (flag("activate")) setActive(saved);
            return {200, {{"profile", saved.toStdString()}, {"active", active().toStdString()}, {"profiles", listing()}}};
        }
        if (route == QLatin1String("profiles") && method == QLatin1String("POST")) {
            const QString op = text("op");
            if (op == QLatin1String("activate")) setActive(text("name"));
            else if (op == QLatin1String("rename")) rename(text("name"), text("to"));
            else if (op == QLatin1String("delete")) remove(text("name"));
            else if (op == QLatin1String("import")) {
                const QString fallback = text("fallback").isEmpty() ? QStringLiteral("Imported") : text("fallback");
                auto [name, menu] = importText(text("text").toUtf8(), fallback);
                const QString saved = save(freeName(name), menu, true);
                return {200, {{"profile", saved.toStdString()}, {"active", active().toStdString()}, {"profiles", listing()}}};
            } else {
                return {400, {{"error", "No such operation: " + op.toStdString()}}};
            }
            return {200, {{"active", active().toStdString()}, {"profiles", listing()}}};
        }
    } catch (const Problem& e) {
        return {400, {{"error", e.what()}}};
    }
    return {404, {{"error", "not found"}}};
}

json editorCatalog() {
    const ui::Definitions& d = ui::Definitions::shipped();
    json tools = json::array();
    for (const BrushEntry& e : brushCatalog()) {
        std::string category = brushCategoryName(e.category);
        std::transform(category.begin(), category.end(), category.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        tools.push_back({{"id", e.id}, {"label", e.label}, {"category", category}, {"icon", e.icon}});
    }
    json settings = json::object();
    for (const BrushSettingSpec& s : brushSettingSpecs()) settings[s.id] = {{"label", s.label}, {"tip", s.hint}};
    // The settings the radial menu sets (app_actions.cpp's optionSwitch and optionValue).
    const json wired = {"stretch", "stretchAddsPoints", "straighten", "collide", "pressure", "smoothMode", "tubeChannel"};
    json icons = json::array();
    for (QString file : QDir(QStringLiteral(":/groomlab/icons")).entryList({QStringLiteral("*.svg")}, QDir::Files)) {
        file.chop(4);
        if (file.startsWith(QLatin1String("groomLab_"))) file = file.mid(9);
        if (file != QLatin1String("app_icon")) icons.push_back(file.toStdString());
    }
    json colors = json::object();
    for (BrushCategory c : brushCategories()) {
        std::string key = brushCategoryName(c);
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        colors[key] = theme::categoryColor(c).name().toStdString();
    }
    return {{"tools", tools}, {"settings", settings}, {"actions", d.get("actions")}, {"choices", d.get("choices")},
            {"wired", wired}, {"icons", icons}, {"colors", colors}, {"host", "app"}};
}

// ---- The server -----------------------------------------------------------------------------------

EditorServer::EditorServer(json catalog, json shipped, QObject* parent)
    : QObject(parent), catalog_(std::move(catalog)), shipped_(std::move(shipped)) {
    QByteArray bytes(18, Qt::Uninitialized);
    for (char& b : bytes) b = static_cast<char>(QRandomGenerator::system()->bounded(256));
    token_ = bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool EditorServer::start() {
    if (server_) return true;
    server_ = new QTcpServer(this);
    if (!server_->listen(QHostAddress::LocalHost, 0)) {
        delete server_;
        server_ = nullptr;
        return false;
    }
    connect(server_, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket* socket = server_->nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                pending_.remove(socket);
                socket->deleteLater();
            });
        }
    });
    return true;
}

QUrl EditorServer::url() const {
    if (!server_) return {};
    return QUrl(QStringLiteral("http://127.0.0.1:%1/%2/").arg(server_->serverPort()).arg(QString::fromLatin1(token_)));
}

void EditorServer::read(QTcpSocket* socket) {
    QByteArray& buffer = pending_[socket];
    buffer += socket->readAll();
    if (buffer.size() > 6'000'000) {
        socket->abort();
        return;
    }
    const qsizetype end = buffer.indexOf("\r\n\r\n");
    if (end < 0) return;
    const QList<QByteArray> lines = buffer.left(end).split('\n');
    const QList<QByteArray> request = lines.value(0).trimmed().split(' ');
    QByteArray host;
    qsizetype length = 0;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype colon = lines[i].indexOf(':');
        if (colon < 0) continue;
        const QByteArray key = lines[i].left(colon).trimmed().toLower(), value = lines[i].mid(colon + 1).trimmed();
        if (key == "host") host = value;
        if (key == "content-length") length = value.toLongLong();
    }
    if (buffer.size() < end + 4 + length) return;  // (the body still coming)
    const Reply reply = answer(request.value(0), request.value(1), host, buffer.mid(end + 4, length));
    pending_.remove(socket);
    QByteArray out = "HTTP/1.1 " + QByteArray::number(reply.status) + (reply.status == 200 ? " OK" : " Error") + "\r\n";
    out += "Content-Type: " + reply.type + "\r\nContent-Length: " + QByteArray::number(reply.body.size()) +
           "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + reply.body;
    socket->write(out);
    socket->disconnectFromHost();
}

EditorServer::Reply EditorServer::answer(const QByteArray& method, const QByteArray& target, const QByteArray& host, const QByteArray& body) {
    auto jsonReply = [](int status, const json& j) { return Reply{status, "application/json; charset=utf-8", QByteArray::fromStdString(j.dump())}; };
    // Only this page: 127.0.0.1 by name (no DNS rebinding) and the token first in the path.
    const QByteArray port = QByteArray::number(server_ ? server_->serverPort() : 0);
    if (host != "127.0.0.1:" + port && host != "localhost:" + port) return jsonReply(403, {{"error", "forbidden"}});
    const QUrl url(QString::fromUtf8(target));
    const QStringList parts = url.path(QUrl::FullyDecoded).split(QLatin1Char('/'));
    if (parts.size() < 2 || parts[1].toLatin1() != token_) return jsonReply(403, {{"error", "forbidden"}});
    const QString rest = parts.mid(2).join(QLatin1Char('/'));
    if (rest == QLatin1String("api/catalog")) return jsonReply(200, catalog_);
    if (rest.startsWith(QLatin1String("api/"))) {
        json in = json::object();
        if (method == "POST") {
            try {
                in = json::parse(body.isEmpty() ? QByteArray("{}").toStdString() : body.toStdString());
            } catch (const json::exception&) {
                return jsonReply(400, {{"error", "not JSON"}});
            }
        }
        auto [status, out] = api(QString::fromLatin1(method), rest.mid(4), QUrlQuery(url), in, shipped_);
        if (method == "POST" && status == 200) emit changed();
        return jsonReply(status, out);
    }
    if (method != "GET") return jsonReply(405, {{"error", "method"}});
    if (rest.startsWith(QLatin1String("icons/"))) {
        QString name = QFileInfo(rest.mid(6)).fileName();
        if (name.endsWith(QLatin1String(".svg"))) name.chop(4);
        for (const QString& file : {QStringLiteral(":/groomlab/icons/%1.svg").arg(name), QStringLiteral(":/groomlab/icons/groomLab_%1.svg").arg(name)}) {
            QFile f(file);
            if (f.open(QIODevice::ReadOnly)) return Reply{200, "image/svg+xml", f.readAll()};
        }
        return jsonReply(404, {{"error", "no icon"}});
    }
    const QString file = rest.isEmpty() ? QStringLiteral("index.html") : rest;
    if (file.contains(QLatin1String("..")) || file.contains(QLatin1Char('\\'))) return jsonReply(404, {{"error", "not found"}});
    QFile f(QStringLiteral(":/groomlab/ui/radial_editor/") + file);
    if (!f.open(QIODevice::ReadOnly)) return jsonReply(404, {{"error", "not found"}});
    const QString ext = QFileInfo(file).suffix();
    const QByteArray type = ext == QLatin1String("html") ? "text/html; charset=utf-8"
                            : ext == QLatin1String("js") ? "text/javascript; charset=utf-8"
                            : ext == QLatin1String("css") ? "text/css; charset=utf-8"
                                                           : "application/octet-stream";
    return Reply{200, type, f.readAll()};
}

}  // namespace groomlab::app::radial
