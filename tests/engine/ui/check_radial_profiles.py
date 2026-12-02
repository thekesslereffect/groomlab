# SPDX-License-Identifier: Apache-2.0
"""engine/ui/radial_profiles.py: the radial menu's profiles (save, use, rename, import, delete, a
broken file showing Default) and the Radial Editor's server (its page, its API, nothing for another
token or host name), in a folder of the test's own. The app's are tests/hosts/app/test_marking_menu.cpp's
AppRadialProfiles.

    python tests/engine/ui/check_radial_profiles.py
"""

import json
import os
import sys
import tempfile
import urllib.error
import urllib.request

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), os.pardir, os.pardir, os.pardir))
UI = os.path.join(ROOT, "engine", "ui")


def main():
    os.environ["GROOMLAB_RADIAL_MENUS"] = tempfile.mkdtemp(prefix="groomlab_radial_")
    sys.path.insert(0, UI)
    import radial_profiles as rp
    with open(os.path.join(UI, "marking_menu.json"), encoding="utf-8") as f:
        shipped = json.load(f)["radialMenu"]

    assert rp.active() == "Default" and rp.radial_menu(shipped) is shipped
    mine = dict(shipped, slots=10)
    assert rp.save("Mine", mine, create=True) == "Mine"
    for bad in ("", "Default", "active", "a/b", ".x", "x" * 60):
        assert rp.name_problem(bad), bad
    try:
        rp.save("MINE", mine, create=True)
        raise AssertionError("a name taken, ignoring case, was saved again")
    except ValueError:
        pass
    rp.set_active("mine")
    assert rp.active() == "Mine" and rp.radial_menu(shipped)["slots"] == 10
    rp.rename("Mine", "Sculpt")
    assert rp.active() == "Sculpt"
    name, menu = rp.import_text(json.dumps(rp.document("Sculpt", mine)))
    assert (name, menu["slots"], rp.free_name(name)) == ("Sculpt", 10, "Sculpt 2")
    assert rp.import_text(json.dumps(shipped), "Bare")[0] == "Bare"
    with open(os.path.join(rp.folder(), "Sculpt.json"), "w") as f:
        f.write("{broken")
    assert rp.radial_menu(shipped) is shipped, "a broken profile shows Default"
    rp.delete("Sculpt")
    assert rp.active() == "Default" and len(rp.profiles()) == 1

    server = rp.EditorServer({"tools": []}, lambda n: "<svg/>" if n == "comb" else None, shipped).start()
    try:
        def call(path, body=None, url=None):
            data = json.dumps(body).encode("utf-8") if body is not None else None
            req = urllib.request.Request((url or server.url) + path, data=data, headers={"Content-Type": "application/json"})
            try:
                with urllib.request.urlopen(req) as r:
                    return r.status, r.read()
            except urllib.error.HTTPError as e:
                return e.code, e.read()

        assert call("")[0] == 200 and b"Radial Editor" in call("")[1]
        assert call("app.js")[0] == 200 and call("icons/comb")[0] == 200 and call("icons/nope")[0] == 404
        assert call("../radial_profiles.py")[0] != 200
        assert call("api/profiles", url=server.url.replace(server.token, "nope"))[0] == 403
        assert call("api/menu", {"profile": "Default", "radialMenu": mine})[0] == 400
        assert call("api/menu", {"profile": "Web", "radialMenu": mine, "create": True, "activate": True})[0] == 200
        assert rp.active() == "Web"
        code, body = call("api/menu?profile=web")
        assert code == 200 and json.loads(body)["radialMenu"]["slots"] == 10
        code, body = call("api/profiles", {"op": "import", "text": json.dumps(rp.document("Web", mine))})
        assert code == 200 and json.loads(body)["profile"] == "Web 2"
    finally:
        server.stop()
    print("radial profiles: ok")


if __name__ == "__main__":
    main()
