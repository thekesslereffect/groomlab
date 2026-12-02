# SPDX-License-Identifier: Apache-2.0
"""Reload GroomLab's radial menu and its Radial Editor in a running Maya: no restart after an edit
to radial_menu.py, the editor's page (engine/ui/radial_editor) or engine/ui/*.json. Paste into the
Script Editor (Python tab) and run, or keep it as a shelf button.

    SYNC = True copies the repo's files into Maya's GroomLab install first: engine/ui (the JSON,
    ui_definitions.py, radial_profiles.py and the editor's page), the app's icons (ui/icons, which
    the editor lists), and the Maya scripts the radial menu uses.

The profiles (the person's own menus) live in %APPDATA%/GroomLab/radial_menus and need no reload:
the menu reads the one in use each time it opens. C++ changes (the plug-in) still need a restart.

The checkout: GROOMLAB_REPO, else the repo this file sits in (run as a file); pasted into the
Script Editor, set REPO below to your checkout.
"""
import importlib
import os
import shutil
import sys

REPO = os.environ.get("GROOMLAB_REPO") or (
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))) if "__file__" in globals() else "")
INSTALL = os.path.join(os.path.expanduser("~"), "Documents", "maya", "modules", "GroomLab")
SYNC = True


def _copy_tree(src, dst):
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d != "__pycache__"]
        here = os.path.join(dst, os.path.relpath(root, src))
        os.makedirs(here, exist_ok=True)
        for name in files:
            if not name.endswith(".pyc"):
                shutil.copy2(os.path.join(root, name), os.path.join(here, name))


if SYNC:
    if not REPO or not os.path.isdir(os.path.join(REPO, "engine", "ui")):
        raise RuntimeError("Set REPO (or GROOMLAB_REPO) to your GroomLab checkout")
    _copy_tree(os.path.join(REPO, "engine", "ui"), os.path.join(INSTALL, "ui"))
    _copy_tree(os.path.join(REPO, "hosts", "app", "icons"), os.path.join(INSTALL, "ui", "icons"))
    for name in ("radial_menu.py", "definitions.py", "qt.py"):
        shutil.copy2(os.path.join(REPO, "hosts", "maya", "scripts", "groomlab", "ui", name),
                     os.path.join(INSTALL, "scripts", "groomlab", "ui", name))

# The definitions: reloading re-reads engine/ui/*.json (its cache starts empty).
from groomlab.ui import definitions, qt
importlib.reload(qt)  # (QtWebEngine, the editor's web view)
importlib.reload(definitions)

# The radial menu: the old menu, settings window and editor server go; the next Alt+S or Radial
# Menu Settings makes them from the new code.
from groomlab.ui import radial_menu
for old in (radial_menu._menu, getattr(radial_menu, "_settings", None)):
    if old is not None:
        try:
            old.close()
            old.deleteLater()
        except RuntimeError:
            pass
if getattr(radial_menu, "_server", None) is not None:
    radial_menu._server.stop()
radial_menu = importlib.reload(sys.modules["groomlab.ui.radial_menu"])
radial_menu._menu = None
print("GroomLab radial menu reloaded: %s look, profile %s" % (
    radial_menu.style()["shape"], definitions.radial_profiles().active()))
