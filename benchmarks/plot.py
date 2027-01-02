#!/usr/bin/env python3
"""Turn a results folder into one self-contained page: plot.py results/NAME"""
import csv
import html
import json
import statistics as st
import sys
from collections import Counter, defaultdict
from pathlib import Path

from viewers import VIEWERS

DOC = {"intel": "Intel manual (PDF, 5057 pages)", "map": "Texas map (PDF, one huge page)",
       "djvu": "Scanned book (DjVu, 324 pages)", "epub": "EPUB book", "cbz": "CBZ comic"}
# title, [(panel title, doc, scenario, action, metric, note)]
SECTIONS = [
    ("Opening a file", "Start of the program to the final sharp page, files already in the disk cache.", [
        ("Intel manual", "intel", "warm", "open", "done_ms", ""),
        ("Texas map", "map", "warm", "open", "done_ms", ""),
        ("Scanned DjVu book", "djvu", "warm", "open", "done_ms", ""),
        ("EPUB book", "epub", "warm", "open", "done_ms", "Each viewer lays out the text itself."),
        ("CBZ comic", "cbz", "warm", "open", "done_ms", "")]),
    ("Zooming", "Last key press to the final sharp image. Blurry previews do not count.", [
        ("Intel manual, to about 2×", "intel", "warm", "zoom_2x", "done_ms", ""),
        ("DjVu book, to about 2×", "djvu", "warm", "zoom_2x", "done_ms", ""),
        ("Texas map, one step", "map", "warm", "zoom_in", "done_ms", ""),
        ("Texas map, to about 2×", "map", "warm", "zoom_2x", "done_ms", ""),
        ("Texas map, to about 8×", "map", "warm", "zoom_deep", "done_ms", "")]),
    ("Moving around and searching", "Differences under 8 ms are less than one frame: read them as ties.", [
        ("Intel manual, jump to page 2500", "intel", "warm", "goto", "done_ms", ""),
        ("Intel manual, next page", "intel", "warm", "next", "done_ms", ""),
        ("DjVu book, next page", "djvu", "warm", "next", "done_ms", ""),
        ("Intel manual, find a word on page 3519", "intel", "search", "search", "done_ms",
         "Sioyek reads all text when it opens the file, see CPU time below.")]),
    ("Memory and CPU time", "Lower is better here too.", [
        ("Peak memory, Intel manual session", "intel", "warm", None, "peak_rss_mib", ""),
        ("Peak memory, Texas map session", "map", "warm", None, "peak_rss_mib",
         "Evince stops zooming early, which saves memory."),
        ("CPU time to open the Intel manual", "intel", "warm", "open", "cpu_ms", "")]),
]
OPTIONAL = {("okular", "epub"): "not tested, needs the optional ebook-tools package",
            ("zathura", "cbz"): "not tested, needs the optional zathura-cb package"}


def num(x):
    return float(x) if x not in ("", None) else None


def fmt(v, metric):
    if metric == "peak_rss_mib":
        return f"{v / 1024:.1f} GiB" if v >= 1024 else f"{v:.0f} MiB"
    if v >= 1000:
        return f"{v / 1000:.1f} s" if v >= 9950 else f"{v / 1000:.2f} s"
    return f"{v:.0f} ms"


def main():
    d = Path(sys.argv[1])
    meta = json.loads((d / "metadata.json").read_text())
    # older results may hold viewers that are no longer compared
    meta["viewers"] = {v: x for v, x in meta["viewers"].items() if v in VIEWERS}
    names = list(meta["viewers"])
    rows = [r for r in csv.DictReader(open(d / "results.csv")) if r["viewer"] in names]
    data, status = defaultdict(list), {}
    for r in rows:
        if r["status"] == "no_change":  # nothing was drawn, so the times mean nothing
            r.update(first_ms="", done_ms="", exact_ms="", cpu_ms="")
        k = (r["doc"], r["scenario"], r["action"], r["viewer"])
        status[k] = r["status"]
        data[k].append(r)
        if r["status"] == "unsupported":
            status[r["doc"], r["viewer"]] = "unsupported"
    runs = Counter((r["doc"], r["scenario"], r["viewer"]) for r in rows
                   if r["action"] == "open" and r["status"] != "unsupported")
    lo, hi = min(runs.values()), max(runs.values())
    # unsupported files get no entry in the charts and the table, only the reason
    why_not = {(doc, v): OPTIONAL.get((v, doc), "does not support this format")
               for doc in DOC for v in names if status.get((doc, v)) == "unsupported"}
    e = html.escape

    def panel(title, doc, sc, act, metric, note):
        bars, out = [], []
        for v in names:
            label = meta["viewers"][v]["label"]
            if (doc, v) in why_not:
                out.append((label, why_not[doc, v]))
                continue
            if act is None:  # whole session: the largest value of each run
                by = defaultdict(float)
                for r in rows:
                    if (r["doc"], r["scenario"], r["viewer"]) == (doc, sc, v) and num(r[metric]):
                        by[r["run"]] = max(by[r["run"]], num(r[metric]))
                # only runs that got to their last action
                vals, rs = [x for run, x in by.items() if any(
                    r["run"] == run and r["action"] != "open" and num(r[metric]) for r in rows)], []
            else:
                rs = data.get((doc, sc, act, v), [])
                vals = [num(r[metric]) for r in rs if num(r[metric]) is not None]
            s = status.get((doc, sc, act, v), "ok")
            if s == "failed":
                out.append((label, meta["viewers"][v]["broken"].get(act, "failed")))
            elif s == "wrong_output" or (act is None and doc in meta["viewers"][v]["wrong_output"]):
                out.append((label, "not comparable: " + meta["viewers"][v]["wrong_output"][doc]))
            elif s == "limited":
                out.append((label, "zoom " + meta["viewers"][v]["limited"][f"{doc} {act}"]))
            elif vals:
                first = [num(r["first_ms"]) for r in rs if (num(r["first_ms"]) or -1) >= 0]
                bars.append((st.median(vals), v, label, vals, first))
            else:
                blank = "no_change" in (s, status.get((doc, sc, "open", v)))
                out.append((label, "no result, the screen did not change when it opened the file"
                            if blank else "no data yet"))
        bars.sort()
        top = max(b[0] for b in bars)
        h = [f'<section class="panel"><h3>{e(title)}</h3><div class="bars" role="list">']
        for m, v, label, vals, first in bars:
            tip = [fmt(m, metric), label]
            tip.append(f"{len(vals)} measurement{'s' if len(vals) > 1 else ''}"
                       + (f", {fmt(min(vals), metric)} to {fmt(max(vals), metric)}" if len(vals) > 1 else ""))
            if metric == "done_ms" and first:
                tip.append(("window appears after " if act == "open" else "first visible change after ")
                           + fmt(st.median(first), metric))
            t = e("|".join(tip), quote=True)
            h.append(f'<div class="row{" me" if v == "lektra" else ""}" role="listitem" tabindex="0" '
                     f'data-tip="{t}" aria-label="{e(", ".join([label, *([tip[0]] + tip[2:])]), quote=True)}">'
                     f'<span class="name">{e(label)}</span><span class="track">'
                     f'<span class="bar" style="width:calc((100% - 62px) * {m / top:.4f})"></span>'
                     f'<span class="val">{fmt(m, metric)}</span></span></div>')
        h.append("</div>")
        for label, why in out:
            h.append(f'<p class="out"><b>{e(label)}</b>: {e(why)}</p>')
        if note:
            h.append(f'<p class="out">{e(note)}</p>')
        return "".join(h) + "</section>"

    body = []
    for title, sub, panels in SECTIONS:
        body.append(f"<h2>{e(title)}</h2><p class='sub'>{e(sub)}</p><div class='grid'>"
                    + "".join(panel(*p) for p in panels) + "</div>")

    keys = list(dict.fromkeys(k[:3] for k in data if k[1:3] and status[k] != "unsupported"))
    order = list(DOC)
    keys.sort(key=lambda k: (order.index(k[0]), ["warm", "cold", "search"].index(k[1])))
    t = ["<table><thead><tr><th>File</th><th>Run</th><th>Action</th>"
         + "".join(f"<th>{e(meta['viewers'][v]['label'])}</th>" for v in names) + "</tr></thead><tbody>"]
    for k in keys:
        cells = []
        for v in names:
            s = status.get((*k, v), "–")
            if (k[0], v) in why_not:
                s = "–"
            vals = [num(r["done_ms"]) for r in data.get((*k, v), []) if num(r["done_ms"]) is not None]
            tag = {"wrong_output": " (wrong output)", "limited": " (limited)"}.get(s, "")
            s = "–" if s == "no_change" else s
            cells.append(f"<td>{f'{st.median(vals):.0f}{tag}' if vals else e(s)}</td>")
        t.append(f"<tr><td>{k[0]}</td><td>{k[1]}</td><td>{k[2]}</td>{''.join(cells)}</tr>")
    t.append("</tbody></table>")
    t += [f'<p class="out"><b>{e(meta["viewers"][v]["label"])}</b>, {e(DOC[doc])}: {e(why)}</p>'
          for (doc, v), why in why_not.items()]
    t += [f'<p class="out"><b>{e(meta["viewers"][v]["label"])}</b>, {e(DOC[doc])}: '
          "no result, the screen did not change when it opened the file</p>"
          for (doc, sc, act, v) in data if (sc, act) == ("warm", "open")
          and status[doc, sc, act, v] == "no_change"]

    n_txt = f"{lo}" if lo == hi else f"{lo} to {hi}"
    warn = ""
    if lo < 5:
        if lo < meta["reps"]:
            why = (f'The run was stopped early: each viewer opened each file {n_txt} times per test, '
                   f'not {meta["reps"]}.')
        else:
            why = f'Each test was run only {"once" if lo == 1 else f"{lo} times"}.'
        warn = (f'<div class="warn"><b>Preliminary.</b> {why} Single measurements can be off by 40%, '
                'so only large differences mean something.</div>')
    sysm = meta["system"]
    vers = "".join(f"<li><b>{e(x['label'])}</b> {e(x['version'].split()[-1])}, {e(x['engine'])}"
                   f"{' for PDF' if v != 'sioyek' else ''}, {e(x['backend'])}</li>"
                   for v, x in meta["viewers"].items())
    page = TEMPLATE
    for k, x in {"WARN": warn, "BODY": "".join(body), "TABLE": "".join(t), "VERS": vers, "N": n_txt, "COUNT": str(len(names)),
                 "SYS": e(f"{sysm['cpu']}, {sysm['ram_gib']:.0f} GiB RAM, Linux {sysm['kernel']}, "
                          f"{sysm['governor']} governor, {'AC power' if sysm['ac_power'] else 'battery'}"),
                 "DATE": e(meta["date"][:10])}.items():
        page = page.replace("{{" + k + "}}", x)
    (d / "report.html").write_text(page)
    print(d / "report.html")


TEMPLATE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Document viewer benchmark</title><style>
:root{color-scheme:light;--bg:#fff;--ink:#191919;--ink2:#666;--line:#e4e4e4;--me:#257de0;--other:#b4b8be;--warn:#fff6e0;--warnl:#f2a600}
@media(prefers-color-scheme:dark){:root:where(:not([data-theme=light])){color-scheme:dark;--bg:#191919;--ink:#efefef;--ink2:#9c9c9c;--line:#333;--me:#338ced;--other:#62666d;--warn:#2d2613;--warnl:#d28e05}}
:root[data-theme=dark]{color-scheme:dark;--bg:#191919;--ink:#efefef;--ink2:#9c9c9c;--line:#333;--me:#338ced;--other:#62666d;--warn:#2d2613;--warnl:#d28e05}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.5 system-ui,sans-serif}
main{max-width:1120px;margin:auto;padding:40px 20px 64px}h1{font-size:32px;line-height:1.2;margin:0 0 8px}
h2{font-size:22px;margin:48px 0 2px}h3{font-size:15px;margin:0 0 10px}.sub,.lead{color:var(--ink2);margin:0 0 18px;max-width:70ch}
.warn{background:var(--warn);border-left:4px solid var(--warnl);padding:12px 16px;margin:20px 0;max-width:80ch}
.key{display:flex;gap:20px;color:var(--ink2);font-size:14px}.key i{display:inline-block;width:12px;height:12px;border-radius:3px;margin-right:6px;vertical-align:-1px}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,320px),1fr));gap:32px 36px}
.row{display:grid;grid-template-columns:76px 1fr;align-items:center;height:26px;border-radius:4px;outline-offset:1px}
.row:hover,.row:focus{background:color-mix(in srgb,var(--ink) 6%,transparent)}
.name{font-size:14px;color:var(--ink2)}.me .name,.me .val{color:var(--ink);font-weight:650}
.track{display:flex;align-items:center;border-left:1px solid var(--line);height:100%}
.bar{height:14px;min-width:2px;background:var(--other);border-radius:0 4px 4px 0;flex:none}.me .bar{background:var(--me)}
.val{font-size:13px;color:var(--ink2);margin-left:6px;white-space:nowrap;font-variant-numeric:tabular-nums}
.out{font-size:13px;color:var(--ink2);margin:6px 0 0}
#tip{position:fixed;pointer-events:none;background:var(--bg);border:1px solid var(--line);border-radius:6px;box-shadow:0 4px 16px #0003;padding:8px 10px;font-size:13px;color:var(--ink2);max-width:280px}
#tip b{display:block;font-size:15px;color:var(--ink)}#tip span{display:block}
details{margin:40px 0}summary{cursor:pointer;font-weight:600}.scroll{overflow-x:auto}
table{border-collapse:collapse;font-size:13px;font-variant-numeric:tabular-nums;margin-top:12px}
th,td{padding:5px 10px;border-bottom:1px solid var(--line);text-align:right;white-space:nowrap}
th:nth-child(-n+3),td:nth-child(-n+3){text-align:left}li{margin:4px 0}.notes{max-width:80ch}
</style></head><body><main>
<h1>Document viewer benchmark</h1>
<p class="lead">How long {{COUNT}} Linux document viewers take until the page on screen is sharp. Shorter bars are better. Measured {{DATE}} by the developer of Lektra, one of the viewers tested.</p>
{{WARN}}
<div class="key"><span><i style="background:var(--me)"></i>Lektra</span><span><i style="background:var(--other)"></i>Other viewers</span></div>
{{BODY}}
<details><summary>All times as a table (median, ms until the final image)</summary><div class="scroll">{{TABLE}}</div></details>
<h2>How it was measured</h2><ul class="notes">
<li>Every viewer ran alone in the same headless 1600×1000, 120 Hz session, with synthetic key presses. An outside program timed the frames on screen; no viewer reported its own numbers.</li>
<li>A page counts as done once 99.5% of the document area matches the final image.</li>
<li>Viewers kept their default settings, except for continuous layout, fit to width and hidden side panels. Lektra also had <code>layout.auto_resize</code> on; without it, it showed the map too small.</li>
<li>Zoom steps differ between viewers, so zoom levels match only roughly.</li>
<li>Sioyek is a development build. Lektra was built from source. The others are distribution packages.</li>
<li>Results are from one computer: {{SYS}}.</li></ul>
<h2>Versions</h2><ul class="notes">{{VERS}}</ul>
</main><div id="tip" hidden></div><script>
const tip=document.getElementById('tip');
function show(r,x,y){tip.replaceChildren(...r.dataset.tip.split('|').map((s,i)=>{const n=document.createElement(i?'span':'b');n.textContent=s;return n}));
tip.hidden=false;const b=tip.getBoundingClientRect();tip.style.left=Math.min(x+14,innerWidth-b.width-8)+'px';tip.style.top=(y+14+b.height>innerHeight?y-b.height-10:y+14)+'px'}
document.querySelectorAll('.row').forEach(r=>{r.onpointermove=e=>show(r,e.clientX,e.clientY);r.onpointerleave=r.onblur=()=>tip.hidden=true;
r.onfocus=()=>{const b=r.getBoundingClientRect();show(r,b.left+80,b.bottom-10)}});
</script></body></html>
"""

if __name__ == "__main__":
    main()
