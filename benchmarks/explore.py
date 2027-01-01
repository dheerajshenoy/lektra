"""Run one viewer through the actions and save a screenshot after each."""
import shutil, sys
from pathlib import Path
from PIL import Image
from session import Session, Run, WORK
from viewers import VIEWERS

file, out = Path(sys.argv[1]), Path(sys.argv[2])
steps = sys.argv[4].split(",")
out.mkdir(parents=True, exist_ok=True)
with Session() as s:
    for name in sys.argv[3].split(","):
        v = VIEWERS[name]
        home = WORK / "home"
        shutil.rmtree(home, ignore_errors=True); home.mkdir()
        v.setup(home)
        Image.new("RGB", (600, 800), "white").save(WORK / "prime.pdf")
        r = Run(s, v, WORK / "prime.pdf", home); r.wait(r.t0, timeout=15000); r.close()
        r = Run(s, v, file, home)
        shots = []
        def snap(label, t0):
            p = out / f"{name}-{label}.ppm"
            res = r.wait(t0, p)
            f = res.pop("frames")
            print(name, label, {k: x for k, x in res.items() if x not in (False,)}, "frames", len(f), flush=True)
            im = Image.open(p).convert("RGB"); im.save(p.with_suffix(".png")); p.unlink()
            shots.append(im.resize((533, 333)))
        try:
            snap("open", r.t0)
            s.cmd("center")
            if v.after_open: snap("fit", r.keys(v.after_open))
            for a in steps:
                if a == "scroll": t = s.cmd("wheel 30 16")["t"]
                elif a.startswith("raw:"): t = r.keys(a[4:].replace("_", " "))
                elif a == "zoom_big": t = r.keys(" ".join([v.keys["zoom_in"]] * v.presses_2x))
                else: t = r.keys(v.keys[a].format(page=2500, term="hottest"))
                snap(a.replace(":", "").replace("+", "-").replace(" ", ""), t)
            print(name, r.memory(), "cpu", r.cpu_ms())
        except Exception as e:
            print(name, "ERR", repr(e))
        r.close()
        if shots:
            sheet = Image.new("RGB", (533 * 3, 333 * ((len(shots) + 2) // 3)))
            for i, im in enumerate(shots): sheet.paste(im, (533 * (i % 3), 333 * (i // 3)))
            sheet.save(out / f"sheet-{name}.png")
