# SPDX-License-Identifier: Apache-2.0
"""The radial menu's profiles, and the Radial Editor's server, for the Python hosts (Maya; Blender
has no radial menu yet). The app does the same in C++ (hosts/app/src/radial_profiles.cpp); the
designer's dev server in JavaScript (tools/radial_designer/server.js). Keep the three in step.

A profile is one radial menu a person made (engine/ui/marking_menu.json's radialMenu, edited in the
Radial Editor): a file in their GroomLab folder, shared by every host on the computer:

    %APPDATA%/GroomLab/radial_menus/<name>.json        (Windows)
    ~/Library/Application Support/GroomLab/radial_menus (macOS)
    $XDG_CONFIG_HOME/GroomLab/radial_menus or ~/.config/GroomLab/radial_menus (Linux)
    $GROOMLAB_RADIAL_MENUS when set (the tests)

    {"groomlabRadialProfile": 1, "name": "Sculpting", "radialMenu": {...}}

An exported profile is the same file, so importing reads it back (or a bare radialMenu, or a whole
marking_menu.json). "Default" is the shipped menu: never a file, read-only, always there. Which one
the hosts show is active.json ({"active": "Sculpting"}); a missing or broken profile shows Default.

    import radial_profiles as rp
    rp.profiles()                      # [{"name": "Default", "builtin": True}, {"name": "Sculpting", ...}]
    rp.save("Sculpting", radial_menu)
    rp.set_active("Sculpting")
    rp.radial_menu(shipped)            # the active one's radialMenu, else `shipped`

The editor (engine/ui/radial_editor: the page) is served on 127.0.0.1 under a random token, so no
other page in a browser can read or write the profiles:

    server = rp.EditorServer(catalog, icon_svg, shipped)   # the host's catalog, icons, Default
    server.start(); server.url                             # http://127.0.0.1:PORT/TOKEN/

Plain Python 3.7 and the standard library only, as ui_definitions.py.
"""

import json
import os
import re
import secrets
import sys
import threading

try:
    from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
except ImportError:  # (Python 3.6)
    from http.server import BaseHTTPRequestHandler, HTTPServer as ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlparse

DEFAULT = "Default"
FORMAT = 1
MAX_NAME = 48
_BAD = re.compile(r'[\\/:*?"<>|\x00-\x1f]')


# ---- The store ------------------------------------------------------------------------------------
def folder():
    """Where the profiles are kept (not made until one is saved)."""
    env = os.environ.get("GROOMLAB_RADIAL_MENUS")
    if env:
        return env
    if sys.platform == "win32":
        base = os.environ.get("APPDATA") or os.path.expanduser("~")
    elif sys.platform == "darwin":
        base = os.path.expanduser("~/Library/Application Support")
    else:
        base = os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
    return os.path.join(base, "GroomLab", "radial_menus")


def name_problem(name):
    """Why `name` can't name a new profile ("" it can): empty, too long, a character a file name
    can't hold, or Default's."""
    name = (name or "").strip()
    if not name:
        return "Give the profile a name"
    if len(name) > MAX_NAME:
        return "Keep the name under %d characters" % MAX_NAME
    if _BAD.search(name) or name.startswith(".") or name.endswith("."):
        return 'A name can\'t hold \\ / : * ? " < > | or start or end with a dot'
    if name.lower() in (DEFAULT.lower(), "active"):
        return '"%s" is taken by GroomLab' % name
    return ""


def _path(name):
    return os.path.join(folder(), name + ".json")


def _find(name):
    """The stored profile's name as its file spells it (names match ignoring case), else None."""
    want = (name or "").strip().lower()
    for n in _names():
        if n.lower() == want:
            return n
    return None


def _names():
    try:
        files = os.listdir(folder())
    except OSError:
        return []
    return sorted((f[:-5] for f in files if f.lower().endswith(".json") and f.lower() != "active.json"
                   and not name_problem(f[:-5])), key=lambda n: n.lower())


def profiles():
    """Every profile, Default first: [{"name", "builtin"}]."""
    return [{"name": DEFAULT, "builtin": True}] + [{"name": n, "builtin": False} for n in _names()]


def _read(path):
    with open(path, "rb") as f:
        return json.loads(f.read().decode("utf-8"))


def _write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write((json.dumps(data, indent=2, ensure_ascii=False) + "\n").encode("utf-8"))
    os.replace(tmp, path)


def valid_menu(menu):
    """Whether `menu` reads as a radialMenu: a dict with a list of items."""
    return isinstance(menu, dict) and isinstance(menu.get("items"), list)


def load(name, shipped):
    """The profile's radialMenu (Default: `shipped`). Raises KeyError for none of that name,
    ValueError for a file that isn't one."""
    if (name or "").strip().lower() == DEFAULT.lower():
        return shipped
    found = _find(name)
    if found is None:
        raise KeyError("No radial menu profile named %s" % name)
    menu = menu_of(_read(_path(found)))
    if menu is None:
        raise ValueError("%s is not a radial menu profile" % _path(found))
    return menu


def menu_of(data):
    """The radialMenu in an exported profile, a bare radialMenu or a marking_menu.json; None none."""
    if isinstance(data, dict) and valid_menu(data.get("radialMenu")):
        return data["radialMenu"]
    if valid_menu(data):
        return data
    return None


def document(name, menu):
    """A profile's file (and its export)."""
    return {"groomlabRadialProfile": FORMAT, "name": name, "radialMenu": menu}


def save(name, menu, create=False):
    """Writes the profile (`create`: a new one, refused when the name is taken). Returns its name."""
    if not valid_menu(menu):
        raise ValueError("Not a radial menu (it has no items)")
    found = _find(name)
    if found is None or create:
        problem = name_problem(name) or ('A profile named "%s" is here already' % found if found else "")
        if problem:
            raise ValueError(problem)
        found = name.strip()
    _write(_path(found), document(found, menu))
    return found


def rename(old, new):
    found = _find(old)
    if found is None:
        raise KeyError("No radial menu profile named %s" % old)
    new = (new or "").strip()
    taken = _find(new)
    problem = name_problem(new) or ('A profile named "%s" is here already' % taken if taken and taken != found else "")
    if problem:
        raise ValueError(problem)
    menu = load(found, None)
    was_active = active() == found
    _write(_path(new), document(new, menu))
    if new != found:
        try:
            os.remove(_path(found))
        except OSError:
            pass
    if was_active:
        set_active(new)
    return new


def delete(name):
    found = _find(name)
    if found is None:
        raise KeyError("No radial menu profile named %s" % name)
    was_active = active() == found
    os.remove(_path(found))
    if was_active:
        set_active(DEFAULT)


def _active_file():
    try:
        return str(_read(os.path.join(folder(), "active.json")).get("active") or DEFAULT)
    except (OSError, ValueError, AttributeError):
        return DEFAULT


def active():
    """The profile the hosts show: its name, Default when the one named is gone."""
    name = _active_file()
    return _find(name) or DEFAULT


def set_active(name):
    found = DEFAULT if (name or "").strip().lower() == DEFAULT.lower() else _find(name)
    if found is None:
        raise KeyError("No radial menu profile named %s" % name)
    _write(os.path.join(folder(), "active.json"), {"active": found})
    return found


def radial_menu(shipped):
    """The radialMenu the hosts show: the active profile's, else `shipped` (a broken file too)."""
    name = active()
    if name == DEFAULT:
        return shipped
    try:
        return load(name, shipped)
    except (KeyError, OSError, ValueError):
        return shipped


def import_text(text, fallback_name="Imported"):
    """An imported file's (name, radialMenu): its name, else `fallback_name`. Raises ValueError."""
    try:
        data = json.loads(text)
    except ValueError as e:
        raise ValueError("Not JSON: %s" % e)
    menu = menu_of(data)
    if menu is None:
        raise ValueError("No radial menu in it (no radialMenu with items)")
    name = data.get("name") if isinstance(data, dict) and isinstance(data.get("name"), str) else ""
    return (name.strip() or fallback_name), menu


def free_name(name):
    """`name`, or "name 2", "name 3" ... the first no profile has."""
    base = (name or "").strip()[:MAX_NAME - 4] or "Profile"
    if name_problem(base):
        base = "Profile"
    out, k = base, 2
    while _find(out) is not None:
        out = "%s %d" % (base, k)
        k += 1
    return out


# ---- The editor's server ---------------------------------------------------------------------------
PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "radial_editor")
_TYPES = {".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8",
          ".css": "text/css; charset=utf-8", ".svg": "image/svg+xml"}


def api(method, route, query, body, shipped):
    """One call of the editor's API (the same in server.js and the app): (status, JSON)."""
    if route == "profiles" and method == "GET":
        return 200, {"profiles": profiles(), "active": active(), "folder": folder()}
    if route == "menu" and method == "GET":
        name = (query.get("profile") or [active()])[0]
        try:
            return 200, {"profile": _find(name) or DEFAULT, "builtin": _find(name) is None,
                         "radialMenu": load(name, shipped)}
        except (KeyError, ValueError, OSError) as e:
            return 404, {"error": str(e).strip("'\"")}
    if route == "menu" and method == "POST":
        name = body.get("profile") or ""
        if name.strip().lower() == DEFAULT.lower():
            return 400, {"error": "Default is GroomLab's own menu: save it as a new profile"}
        try:
            saved = save(name, body.get("radialMenu"), create=bool(body.get("create")))
            if body.get("activate"):
                set_active(saved)
        except (KeyError, ValueError, OSError) as e:
            return 400, {"error": str(e).strip("'\"")}
        return 200, {"profile": saved, "active": active(), "profiles": profiles()}
    if route == "profiles" and method == "POST":
        op = body.get("op")
        try:
            if op == "activate":
                set_active(body.get("name"))
            elif op == "rename":
                rename(body.get("name"), body.get("to"))
            elif op == "delete":
                delete(body.get("name"))
            elif op == "import":
                name, menu = import_text(body.get("text") or "", body.get("fallback") or "Imported")
                return 200, {"profile": save(free_name(name), menu, create=True), "active": active(),
                             "profiles": profiles()}
            else:
                return 400, {"error": "No such operation: %s" % op}
        except (KeyError, ValueError, OSError) as e:
            return 400, {"error": str(e).strip("'\"")}
        return 200, {"active": active(), "profiles": profiles()}
    return 404, {"error": "not found"}


class EditorServer(object):
    """The Radial Editor served for one host: `catalog` (a dict: the tools, settings, actions,
    choices, wired options, icons and category colors the page lists, made by the host on its main
    thread), `icon_svg` (name -> an SVG's text, or None) and `shipped` (Default's radialMenu).
    `changed` (optional) is called, on the server's thread, after a profile is saved or picked."""

    def __init__(self, catalog, icon_svg, shipped, changed=None, host="maya"):
        self.catalog = dict(catalog, host=host)
        self.icon_svg = icon_svg
        self.shipped = shipped
        self.changed = changed
        self.token = secrets.token_urlsafe(18)
        self._httpd = None
        self._thread = None

    @property
    def url(self):
        return "http://127.0.0.1:%d/%s/" % (self._httpd.server_address[1], self.token) if self._httpd else ""

    def start(self):
        if self._httpd is not None:
            return self
        owner = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def _send(self, code, body, kind="application/json; charset=utf-8"):
                data = body if isinstance(body, bytes) else json.dumps(body).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", kind)
                self.send_header("Content-Length", str(len(data)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(data)

            def _route(self):
                # Only this page: 127.0.0.1 by name (no DNS rebinding) and the token first in the path.
                port = owner._httpd.server_address[1]
                if self.headers.get("Host") not in ("127.0.0.1:%d" % port, "localhost:%d" % port):
                    return None, None
                url = urlparse(self.path)
                parts = unquote(url.path).split("/")
                if len(parts) < 2 or not secrets.compare_digest(parts[1], owner.token):
                    return None, None
                return "/".join(parts[2:]), parse_qs(url.query)

            def _handle(self, method):
                rest, query = self._route()
                if rest is None:
                    return self._send(403, {"error": "forbidden"})
                try:
                    if rest == "api/catalog":
                        return self._send(200, owner.catalog)
                    if rest.startswith("api/"):
                        body = {}
                        if method == "POST":
                            length = int(self.headers.get("Content-Length") or 0)
                            if length > 5000000:
                                return self._send(413, {"error": "too big"})
                            body = json.loads(self.rfile.read(length).decode("utf-8") or "{}")
                        code, out = api(method, rest[4:], query, body, owner.shipped)
                        if method == "POST" and code == 200 and owner.changed:
                            owner.changed()
                        return self._send(code, out)
                    if rest.startswith("icons/") and method == "GET":
                        svg = owner.icon_svg(os.path.basename(rest[6:]).replace(".svg", ""))
                        return self._send(200, svg.encode("utf-8"), _TYPES[".svg"]) if svg else self._send(404, {"error": "no icon"})
                    if method != "GET":
                        return self._send(405, {"error": "method"})
                    file = os.path.normpath(os.path.join(PAGE, rest or "index.html"))
                    if not file.startswith(PAGE + os.sep) or not os.path.isfile(file):
                        return self._send(404, {"error": "not found"})
                    with open(file, "rb") as f:
                        return self._send(200, f.read(), _TYPES.get(os.path.splitext(file)[1], "application/octet-stream"))
                except Exception as e:  # (the page shows it; the server keeps going)
                    return self._send(500, {"error": str(e)})

            def do_GET(self):
                self._handle("GET")

            def do_POST(self):
                self._handle("POST")

        self._httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._httpd.daemon_threads = True
        self._thread = threading.Thread(target=self._httpd.serve_forever, name="GroomLabRadialEditor")
        self._thread.daemon = True
        self._thread.start()
        return self

    def stop(self):
        if self._httpd is not None:
            self._httpd.shutdown()
            self._httpd.server_close()
            self._httpd = None
