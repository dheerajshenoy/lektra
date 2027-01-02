#!/usr/bin/env python3
"""Benchmark document viewers. Writes one CSV row per measured action.

    bench.py <out-dir> [--reps N] [--viewers a,b] [--docs map,intel] [--seed N]

See README.md for what is measured and how.
"""
import argparse
import csv
import datetime
import hashlib
import json
import os
import platform
import random
import shutil
import subprocess
import time
from pathlib import Path

from PIL import Image

from session import BUILD, CROP, HZ, SIZE, WORK, Run, Session
from viewers import CBZ, DJVU, EPUB, PDF, VIEWERS

DL = Path.home() / "Downloads"
NEXT = ["next"] * 5
# name -> path, format, page to jump to, search term, actions
DOCS = {
    "map": (DL / "2025-departmental-map.pdf", PDF, None, None,
            ["zoom_in", "zoom_2x", "zoom_deep", "zoom_out"]),
    "intel": (DL / "intel-big.pdf", PDF, 2500, "hottest",
              ["goto", *NEXT, "zoom_in", "zoom_2x", "zoom_out", "scroll"]),
    "djvu": (DL / "kinginyellow00chamrich.djvu", DJVU, 150, None,
             ["goto", *NEXT, "zoom_in", "zoom_2x", "zoom_out"]),
    "epub": (DL / "accessible_epub_3.epub", EPUB, None, None, NEXT),
    "cbz": (DL / "Hi Flier Kite Catalog 1977.cbz", CBZ, None, None,
            [*NEXT, "zoom_in", "zoom_2x"]),
}
FIELDS = ["run", "rep", "viewer", "doc", "scenario", "action", "index", "status",
          "first_ms", "done_ms", "exact_ms", "changed", "frames", "cpu_ms", "busy_at_end",
          "pss_mib", "peak_rss_mib", "load1", "cpu_temp_c", "started"]


def temp():
    for z in Path("/sys/class/thermal").glob("thermal_zone*"):
        try:
            if "pkg" in (z / "type").read_text():
                return int((z / "temp").read_text()) / 1000
        except OSError:
            pass
    return None


def evict(paths):
    """Drop files from the page cache. Pages another program has mapped stay."""
    for p in paths:
        try:
            fd = os.open(p, os.O_RDONLY)
            os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
            os.close(fd)
        except OSError:
            pass


def mapped_files(run):
    out = set()
    for pid in run.pids():
        try:
            for l in Path(f"/proc/{pid}/maps").read_text().splitlines():
                f = l.split(None, 5)
                if len(f) == 6 and f[5].startswith("/") and os.path.isfile(f[5]):
                    out.add(f[5])
        except OSError:
            pass
    return sorted(out)


def prime(session, v):
    """One launch with an unrelated document, so that no measured run pays for
    first-start work (config creation, shader and plugin caches, welcome
    dialogs). Every run then starts from a copy of this profile."""
    tpl = WORK / f"profile-{v.name}"
    shutil.rmtree(tpl, ignore_errors=True)
    tpl.mkdir()
    v.setup(tpl)
    for _ in range(2):
        r = Run(session, v, WORK / "prime.pdf", tpl)
        r.wait(r.t0, quiet=1500, timeout=20000)
        files = mapped_files(r)
        r.close()
    return tpl, files


def fresh_home(tpl):
    home = WORK / "home"
    shutil.rmtree(home, ignore_errors=True)
    shutil.copytree(tpl, home, symlinks=True,
                    ignore=lambda d, n: [x for x in n if (Path(d) / x).is_socket()])
    return home


def tokens(v, action, doc):
    _, _, page, term, _ = DOCS[doc]
    z = v.keys["zoom_in"]
    if action == "zoom_2x":
        return " ".join([z] * (v.presses(doc)[0] - 1))
    if action == "zoom_deep":
        return " ".join([z] * (v.presses(doc)[1] - v.presses(doc)[0]))
    k = v.keys.get(action)
    return k and k.format(page=page, term=term)


class Bench:
    def __init__(self, args, session):
        self.a, self.s = args, session
        self.out = args.out
        (self.out / "shots").mkdir(parents=True, exist_ok=True)
        self.csv = open(self.out / "results.csv", "w", newline="")
        self.w = csv.DictWriter(self.csv, FIELDS)
        self.w.writeheader()
        self.trace = open(self.out / "frames.jsonl", "w")
        self.n = 0

    def row(self, base, action, index, res, mem=None, shot=None):
        frames = res.pop("frames", [])
        if res.get("died"):
            status = "crashed"
        elif res.get("timed_out"):
            status = "timeout"
        elif res.get("unsupported"):
            status = "unsupported"
        elif res.get("failed"):
            status = "failed"
        elif res["changed"] < 0.005:
            status = "no_change"
        elif base["doc"] in VIEWERS[base["viewer"]].wrong:
            status = "wrong_output"
        elif (base["doc"], action) in VIEWERS[base["viewer"]].limited:
            status = "limited"
        else:
            status = "ok"
        r = {**base, "action": action, "index": index, "status": status, "frames": len(frames),
             **{k: res.get(k) for k in ("first_ms", "done_ms", "exact_ms", "changed", "cpu_ms",
                                        "busy_at_end")},
             **(mem or {})}
        self.w.writerow(r)
        self.csv.flush()
        self.trace.write(json.dumps({"run": base["run"], "action": action, "index": index,
                                     "frames": frames}) + "\n")
        if shot and shot.exists():
            if base["rep"] == 0:
                Image.open(shot).convert("RGB").save(
                    self.out / "shots" / f"{base['doc']}-{base['viewer']}-{base['scenario']}-{action}{index}.png")
            shot.unlink()
        return status

    def one(self, rep, name, doc, scenario):
        v = VIEWERS[name]
        path, _, _, _, actions = DOCS[doc]
        self.n += 1
        home = fresh_home(self.tpl[name][0])
        if scenario == "cold":
            evict([path, *self.tpl[name][1]])
        else:
            path.read_bytes()
        base = dict(run=self.n, rep=rep, viewer=name, doc=doc, scenario=scenario,
                    load1=os.getloadavg()[0], cpu_temp_c=temp(),
                    started=datetime.datetime.now().isoformat(timespec="seconds"))
        shot = WORK / "shot.ppm"
        run = Run(self.s, v, path, home)
        try:
            res = run.wait(run.t0, shot)
            # A viewer can idle for over 1 s before its window appears
            while (res["changed"] < 0.005 and not res["died"] and not res["timed_out"]
                   and time.monotonic_ns() - run.t0 < 60e9):
                cpu = res["cpu_ms"]
                res = run.wait(run.t0, shot)
                res["cpu_ms"] += cpu
            st = self.row(base, "open", 0, res, run.memory(), shot)
            if scenario == "cold" or st not in ("ok", "wrong_output"):
                return st
            self.s.cmd("center")
            if v.after_open:
                run.wait(run.keys(v.after_open), quiet=300)
            todo = ["search"] if scenario == "search" else actions
            seen = {}
            for i, act in enumerate(todo):
                idx = seen[act] = seen.get(act, -1) + 1
                if act in v.broken:
                    self.row(base, act, idx, {"failed": True})
                    continue
                if act == "scroll":
                    t = self.s.cmd("wheel 30 16")["t"]
                else:
                    t = run.keys(tokens(v, act, doc), gap=5 if act == "search" else 30)
                # Some viewers stay busy long after the picture is complete.
                still = {"search": 0}.get(act, 20000 if doc == "map" else 5000)
                res = run.wait(t, shot, timeout=90000, still=still)
                mem = run.memory() if i == len(todo) - 1 else None
                st = self.row(base, act, idx, res, mem, shot)
                if st in ("crashed", "timeout"):
                    return st
            return "ok"
        finally:
            run.close()

    def go(self):
        names = self.a.viewers
        self.tpl = {n: prime(self.s, VIEWERS[n]) for n in names}
        jobs = []
        for rep in range(self.a.reps):
            block = []
            for d in self.a.docs:
                for n in names:
                    if DOCS[d][1] not in VIEWERS[n].formats:
                        if rep == 0:
                            self.n += 1
                            self.row(dict(run=self.n, rep=0, viewer=n, doc=d, scenario="warm"),
                                     "open", 0, {"unsupported": True})
                        continue
                    for sc in self.a.scenarios:
                        if sc != "search" or DOCS[d][3]:
                            block.append((rep, n, d, sc))
            random.Random(self.a.seed + rep).shuffle(block)
            jobs += block
        t = time.time()
        for i, j in enumerate(jobs):
            try:
                st = self.one(*j)
            except Exception as e:
                st = f"harness error: {e!r}"
                print(j, st, flush=True)
                if self.s.probe.poll() is not None or self.s.sway.poll() is not None:
                    raise
            print(f"[{i + 1}/{len(jobs)} {time.time() - t:.0f}s] {j} {st}", flush=True)


def sh(*c):
    return subprocess.run(c, capture_output=True, text=True).stdout.strip()


def metadata(a):
    cpu = next(l.split(":")[1].strip() for l in open("/proc/cpuinfo") if l.startswith("model name"))
    docs = {}
    for d in a.docs:
        p = DOCS[d][0]
        docs[d] = {"file": p.name, "bytes": p.stat().st_size, "format": DOCS[d][1],
                   "sha256": hashlib.sha256(p.read_bytes()).hexdigest(),
                   "jump_page": DOCS[d][2], "search_term": DOCS[d][3]}
    return {
        "date": datetime.datetime.now().isoformat(timespec="seconds"),
        "reps": a.reps, "seed": a.seed,
        "system": {"cpu": cpu, "threads": os.cpu_count(),
                   "ram_gib": round(os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE") / 2**30, 1),
                   "kernel": platform.release(),
                   "governor": Path("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor").read_text().strip(),
                   "ac_power": Path("/sys/class/power_supply/AC/online").read_text().strip() == "1",
                   "gpu": sh("sh", "-c", "lspci | grep -iE 'vga|3d'"),
                   "compositor": sh("sway", "--version")},
        "display": {"size": SIZE, "hz": HZ, "measured_region": CROP},
        "viewers": {n: {"label": VIEWERS[n].label, "engine": VIEWERS[n].engine,
                        "version": sh(*VIEWERS[n].version_cmd()),
                        "backend": "XWayland" if VIEWERS[n].env.get("GDK_BACKEND") == "x11" else "Wayland",
                        "zoom_presses": {d: VIEWERS[n].presses(d) for d in a.docs},
                        "wrong_output": VIEWERS[n].wrong,
                        "limited": {" ".join(k): x for k, x in VIEWERS[n].limited.items()},
                        "keys": VIEWERS[n].keys, "broken": VIEWERS[n].broken} for n in a.viewers},
        "libraries": sh("pacman", "-Q", "poppler", "libmupdf", "zathura-pdf-mupdf", "zathura-djvu",
                        "djvulibre", "qt6-base", "gtk3", "gtk4", "mesa").splitlines(),
        "docs": docs,
    }


def main():
    p = argparse.ArgumentParser()
    p.add_argument("out", type=Path)
    p.add_argument("--reps", type=int, default=10)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--viewers", type=lambda s: s.split(","), default=list(VIEWERS))
    p.add_argument("--docs", type=lambda s: s.split(","), default=list(DOCS))
    p.add_argument("--scenarios", type=lambda s: s.split(","), default=["warm", "cold", "search"])
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    (a.out / "metadata.json").write_text(json.dumps(metadata(a), indent=2) + "\n")
    WORK.mkdir(parents=True, exist_ok=True)
    # a one-page document for priming, unrelated to the measured ones
    Image.new("RGB", (600, 800), "white").save(WORK / "prime.pdf")
    with Session() as s:
        Bench(a, s).go()


if __name__ == "__main__":
    main()
