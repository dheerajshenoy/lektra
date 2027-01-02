"""A private headless sway session, the probe in it, and viewer runs."""
import json
import os
import shutil
import signal
import subprocess
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD = HERE / "build"
# BENCH_ID keeps sessions apart. Only for checking behaviour: timings are
# meaningless when two sessions run at once.
ID = os.environ.get("BENCH_ID", "main")
WORK = BUILD / f"work-{ID}"
RUNTIME = Path(f"/run/user/{os.getuid()}/viewer-bench-{ID}")
SIZE = (1600, 1000)
HZ = 120
# Measured region: free of title bars, toolbars, status bars, scroll bars, search
# bars and the side panel Evince opens for a search, in all viewers.
CROP = (160, 120, 1540, 900)
CGROOT = Path("/sys/fs/cgroup")


class Session:
    def __enter__(self):
        shutil.rmtree(RUNTIME, ignore_errors=True)
        RUNTIME.mkdir(mode=0o700)
        WORK.mkdir(parents=True, exist_ok=True)
        cfg = WORK / "sway.conf"
        cfg.write_text(
            f"output HEADLESS-1 mode --custom {SIZE[0]}x{SIZE[1]}@{HZ}Hz\n"
            "output HEADLESS-1 bg #204060 solid_color\n"
            "default_border none\ndefault_floating_border none\n"
            "focus_follows_mouse no\nxwayland enable\n"
            # dialogs float, viewers fill the screen
            f"exec env > {RUNTIME}/env\n")
        env = {k: v for k, v in os.environ.items()
               if k not in ("WAYLAND_DISPLAY", "DISPLAY", "SWAYSOCK", "DBUS_SESSION_BUS_ADDRESS")}
        env.update(XDG_RUNTIME_DIR=str(RUNTIME), WLR_BACKENDS="headless",
                   WLR_LIBINPUT_NO_DEVICES="1", XDG_CURRENT_DESKTOP="sway")
        self.log = open(WORK / "sway.log", "w")
        self.sway = subprocess.Popen(["dbus-run-session", "--", "sway", "-c", str(cfg)],
                                     env=env, stdout=self.log, stderr=self.log,
                                     start_new_session=True)
        for _ in range(100):
            time.sleep(0.1)
            if (RUNTIME / "env").exists() and "SWAYSOCK" in (RUNTIME / "env").read_text():
                break
        else:
            raise RuntimeError("sway did not start, see sway.log")
        inner = dict(l.split("=", 1) for l in (RUNTIME / "env").read_text().splitlines() if "=" in l)
        self.env = {k: inner[k] for k in
                    ("WAYLAND_DISPLAY", "DISPLAY", "SWAYSOCK", "DBUS_SESSION_BUS_ADDRESS")}
        self.env["XDG_RUNTIME_DIR"] = str(RUNTIME)
        time.sleep(0.5)
        self.start_probe()
        return self

    def start_probe(self):
        self.probe = subprocess.Popen([BUILD / "wlprobe", *map(str, CROP)],
                                      env={**os.environ, **self.env}, text=True, bufsize=1,
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=self.log)
        ready = json.loads(self.probe.stdout.readline())
        assert (ready["width"], ready["height"]) == SIZE, ready

    def cmd(self, line):
        self.probe.stdin.write(line + "\n")
        return json.loads(self.probe.stdout.readline())

    def swaymsg(self, *args):
        return subprocess.run(["swaymsg", *args], env={**os.environ, **self.env},
                              capture_output=True, text=True).stdout

    def windows(self):
        out = []

        def walk(n):
            if n.get("pid") and n.get("type") in ("con", "floating_con"):
                out.append(n)
            for c in n.get("nodes", []) + n.get("floating_nodes", []):
                walk(c)
        walk(json.loads(self.swaymsg("-t", "get_tree", "-r")))
        return out

    def __exit__(self, *exc):
        for p in (self.probe, self.sway):
            try:
                if p is self.sway:
                    os.killpg(p.pid, signal.SIGTERM)
                else:
                    p.terminate()
                p.wait(5)
            except Exception:
                p.kill()
        shutil.rmtree(RUNTIME, ignore_errors=True)


class Run:
    """One launch of one viewer."""
    serial = 0

    def __init__(self, session, viewer, file, home):
        Run.serial += 1
        self.s, self.v, self.file = session, viewer, file
        self.unit = f"viewer-bench-{os.getpid()}-{Run.serial}"
        stamp = WORK / "stamp"
        stamp.unlink(missing_ok=True)
        env = {**session.env, "HOME": str(home),
               "XDG_CONFIG_HOME": f"{home}/.config", "XDG_CACHE_HOME": f"{home}/.cache",
               "XDG_DATA_HOME": f"{home}/.local/share", "XDG_STATE_HOME": f"{home}/.local/state",
               "QT_QPA_PLATFORM": "wayland", "GDK_BACKEND": "wayland",
               "LANG": "C.UTF-8", "LC_ALL": "C.UTF-8", **viewer.env}
        # No viewer may open a browser or another program.
        stub = WORK / "stub"
        stub.mkdir(exist_ok=True)
        for prog in ("xdg-open", "gio", "kde-open", "gdbus", "x-www-browser"):
            (stub / prog).write_text("#!/bin/sh\nexit 1\n")
            (stub / prog).chmod(0o755)
        env["PATH"] = f"{stub}:/usr/bin"
        env["BROWSER"] = "/bin/false"
        if env["GDK_BACKEND"] != "x11":
            env.pop("DISPLAY")
        drop = ("DISPLAY", "XDG_CURRENT_DESKTOP", "QT_QPA_PLATFORMTHEME", "QT_STYLE_OVERRIDE",
                "GTK_THEME", "GTK_MODULES")
        unset = [a for k in drop for a in ("-u", k)]
        self.out = open(WORK / f"{viewer.name}.log", "a")
        self.proc = subprocess.Popen(
            ["systemd-run", "--user", "--scope", "--quiet", "--collect", f"--unit={self.unit}",
             "env", *unset, *[f"{k}={val}" for k, val in env.items()],
             str(BUILD / "launch"), str(stamp), *viewer.argv(file)],
            stdout=self.out, stderr=self.out, stdin=subprocess.DEVNULL, cwd=home)
        for _ in range(2000):
            if stamp.exists() and stamp.read_text().endswith("\n"):
                break
            time.sleep(0.001)
        else:
            raise RuntimeError(f"{viewer.name} was not launched")
        t, pid = stamp.read_text().split()
        self.t0, self.pid = int(t), int(pid)
        self.cg = CGROOT / Path(f"/proc/{pid}/cgroup").read_text().split("::")[1].strip().lstrip("/")

    def wait(self, t0, shot="-", quiet=1000, timeout=60000, still=20000):
        return self.s.cmd(f"wait {t0} {self.cg} {quiet} {timeout} {shot} {still}")

    def keys(self, tokens, gap=30):
        return self.s.cmd(f"keys {gap} {tokens}")["t"]

    def pids(self):
        try:
            return [int(p) for p in (self.cg / "cgroup.procs").read_text().split()]
        except OSError:
            return []

    def memory(self):
        """PSS now and summed peak RSS of all processes, in MiB."""
        pss = hwm = 0
        for p in self.pids():
            try:
                for l in Path(f"/proc/{p}/smaps_rollup").read_text().splitlines():
                    if l.startswith("Pss:"):
                        pss += int(l.split()[1])
                for l in Path(f"/proc/{p}/status").read_text().splitlines():
                    if l.startswith("VmHWM:"):
                        hwm += int(l.split()[1])
            except OSError:
                pass
        return {"pss_mib": round(pss / 1024, 1), "peak_rss_mib": round(hwm / 1024, 1)}

    def cpu_ms(self):
        try:
            return int((self.cg / "cpu.stat").read_text().split()[1]) / 1000
        except OSError:
            return None

    def close(self):
        """Close the windows politely, then kill what is left of this run."""
        for w in self.s.windows():
            self.s.swaymsg(f"[con_id={w['id']}]", "kill")
        end = time.time() + 2
        while self.pids() and time.time() < end:
            time.sleep(0.05)
        subprocess.run(["systemctl", "--user", "kill", "--signal=KILL", f"{self.unit}.scope"],
                       capture_output=True)
        self.proc.wait(5)
        self.out.close()
        end = time.time() + 3
        while self.s.windows() and time.time() < end:
            time.sleep(0.05)
        time.sleep(0.3)
