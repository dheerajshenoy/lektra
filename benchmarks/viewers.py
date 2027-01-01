"""One adapter per viewer: isolated config, command line, and default keys.

Config only equalises what has to match for a fair comparison: continuous
vertical layout, fit to width, side panels closed. Everything else, caches
and prerendering included, stays at the viewer's default.
"""
import os
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PDF, DJVU, EPUB, CBZ = "pdf", "djvu", "epub", "cbz"


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


class Viewer:
    name = ""
    label = ""
    engine = ""
    formats = {PDF}
    env = {}
    after_open = ""         # keys needed to reach fit width
    keys = {}               # action -> probe tokens
    broken = {}             # action -> why it cannot be measured
    wrong = {}              # doc -> what is wrong with the picture
    limited = {}            # (doc, action) -> zoom limit reached
    zoom_step = None        # factor of one zoom_in
    presses_2x = 0          # presses from fit width to about 2x
    presses_8x = 0          # ... and to about 8x

    def setup(self, home):
        pass

    def presses(self, doc):
        """Zoom steps from fit width to about 2x and 8x."""
        return self.presses_2x, self.presses_8x

    def argv(self, file):
        return [self.name, str(file)]

    def version_cmd(self):
        return ["pacman", "-Q", self.name]


class Lektra(Viewer):
    name, label, engine = "lektra", "Lektra", "MuPDF"
    formats = {PDF, DJVU, EPUB, CBZ}
    zoom_step, presses_2x, presses_8x = 1.25, 3, 9
    keys = dict(next="shift+j", goto="ctrl+g sleep:400 text:{page} sleep:200 Return",
                zoom_in="equal", zoom_out="minus",
                search="slash sleep:400 text:{term} mark Return")

    def setup(self, home):
        # Without this, Lektra fits the page before the compositor has given the
        # window its size, and large pages stay small.
        write(home / ".config/lektra/config.toml", "[layout]\nauto_resize = true\n")

    def argv(self, file):
        exe = os.environ.get("LEKTRA", str(REPO / "build-bench/lektra"))
        return [exe, "--foreground", str(file)]

    def version_cmd(self):
        return ["git", "-C", str(REPO), "describe", "--always", "--tags", "--dirty"]


class Okular(Viewer):
    name, label, engine = "okular", "Okular", "Poppler"
    # EPUB needs the optional ebook-tools library
    formats = {PDF, DJVU, CBZ} | ({EPUB} if Path("/usr/lib/libepub.so").exists() else set())
    zoom_step, presses_2x, presses_8x = None, 2, 4

    def presses(self, doc):
        # Okular steps through a fixed list: 50, 66, 75, 100, ... 200, 400 %
        return {"map": (3, 8), "djvu": (3, 0), "cbz": (3, 0)}.get(doc, (2, 0))

    keys = dict(next="Right", goto="ctrl+g sleep:400 text:{page} sleep:200 Return",
                zoom_in="ctrl+equal", zoom_out="ctrl+minus",
                search="ctrl+f sleep:400 text:{term} mark Return")

    def setup(self, home):
        write(home / ".config/okularpartrc",
              "[PageView]\nViewContinuous=true\n\n[Zoom]\nZoomMode=1\n")
        write(home / ".config/okularrc", "[General]\nShowSidebar=false\n")


class Qpdfview(Viewer):
    name, label, engine = "qpdfview", "qpdfview", "Poppler"
    formats = {PDF, DJVU}
    zoom_step, presses_2x, presses_8x = 1.1, 7, 22
    keys = dict(next="Right", goto="ctrl+j sleep:400 text:{page} sleep:200 Return",
                zoom_in="ctrl+Up", zoom_out="ctrl+Down",
                search="ctrl+f sleep:400 text:{term} mark Return")

    def setup(self, home):
        write(home / ".config/qpdfview/qpdfview.conf",
              "[documentView]\ncontinuousMode=true\nscaleMode=1\n")


class Sioyek(Viewer):
    name, label, engine = "sioyek", "Sioyek", "MuPDF"
    formats = {PDF, EPUB, CBZ}
    after_open = "equal"
    zoom_step, presses_2x, presses_8x = 1.2, 4, 11
    keys = dict(next="ctrl+Next", goto="Home sleep:400 text:{page} sleep:200 Return",
                zoom_in="plus", zoom_out="minus",
                search="slash sleep:400 text:{term} mark Return n")
    exe = os.environ.get("SIOYEK", str(Path.home() / "Gits/sioyek/build/sioyek"))

    def argv(self, file):
        return [self.exe, str(file)]

    def version_cmd(self):
        return ["git", "-C", str(Path(self.exe).parent), "describe", "--always", "--tags"]


class GnomeStyle(Viewer):
    schema = ""
    zoom_step, presses_2x, presses_8x = 1.2, 4, 11
    keys = dict(next="ctrl+Next", goto="ctrl+l sleep:400 text:{page} sleep:200 Return",
                zoom_in="ctrl+equal", zoom_out="ctrl+minus",
                search="ctrl+f sleep:400 text:{term} mark Return")
    env = {"GSETTINGS_BACKEND": "keyfile"}

    def setup(self, home):
        write(home / ".config/glib-2.0/settings/keyfile",
              f"[{self.schema}]\ncontinuous=true\nshow-sidebar=false\n"
              "sizing-mode='fit-width'\n")


class Evince(GnomeStyle):
    name, label, engine = "evince", "Evince", "Poppler"
    formats = {PDF, DJVU, CBZ}
    schema = "org/gnome/evince/default"
    limited = {("map", "zoom_deep"): "stops at about 2.3x"}


class Atril(GnomeStyle):
    name, label, engine = "atril", "Atril", "Poppler"
    formats = {PDF, DJVU, EPUB, CBZ}
    schema = "org/mate/atril/default"
    # Zooming does nothing in Atril 1.28.10 on native Wayland.
    env = {"GSETTINGS_BACKEND": "keyfile", "GDK_BACKEND": "x11"}
    broken = {"goto": "the page box of Atril 1.28.10 always goes to page 1"}


class Papers(GnomeStyle):
    name, label, engine = "papers", "Papers", "Poppler"
    formats = {PDF, DJVU, CBZ}
    schema = "org/gnome/papers/default"
    limited = {("map", "zoom_deep"): "stops at about 4.6x"}


class Zathura(Viewer):
    name, label, engine = "zathura", "Zathura", "MuPDF"
    # CBZ needs the optional zathura-cb plugin
    formats = {PDF, DJVU, EPUB} | ({CBZ} if Path("/usr/lib/zathura/libcb.so").exists() else set())
    zoom_step, presses_2x, presses_8x = None, 7, 22
    wrong = {"map": "huge stray letters are drawn over the map"}
    keys = dict(next="shift+j", goto="text:{page} shift+g",
                zoom_in="plus", zoom_out="minus",
                search="slash sleep:400 text:{term} mark Return")

    def setup(self, home):
        write(home / ".config/zathura/zathurarc", "set adjust-open width\n")


VIEWERS = {v.name: v for v in
           (Lektra(), Okular(), Qpdfview(), Sioyek(), Evince(), Atril(), Papers(), Zathura())}
