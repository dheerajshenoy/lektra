# Document viewer benchmark

Compares Lektra with Okular, qpdfview, Sioyek, Evince, Atril, Papers and
Zathura. All viewers are timed from the outside, by looking at the screen:
none of them, Lektra included, reports its own numbers.

This benchmark is written by the Lektra project. The raw data and everything
needed to repeat it are here so that you can check it.

## Running

    make
    python3 bench.py results/NAME --reps 10

Needs sway, wlr-protocols, wayland-scanner, libxkbcommon and Pillow, and a
Release build of Lektra in `../build-bench` (or `LEKTRA=/path`). `SIOYEK=/path`
sets the Sioyek binary. Documents are listed in `DOCS` in `bench.py`.

Use AC power and the `performance` governor, and leave the machine alone while
it runs. Never run two timing sessions at once.

`python3 plot.py results/NAME` turns the results into one self-contained page,
`report.html`.

`explore.py` runs one viewer through some actions and saves screenshots, to
check that an adapter in `viewers.py` does what it should.

## How it measures

A private headless sway session (1600x1000, 120 Hz) shows one viewer at a
time. `wlprobe` sends the input and receives every frame the compositor draws,
on the same clock. Each frame is reduced to one hash per 20x20 pixel tile of
the document area; toolbars and scroll bars are left out.

- `first_ms`: input to the first frame in which 0.5% of the tiles changed.
  When a file is opened, this is when the window appears.
- `done_ms`: input to the frame from which at least 99.5% of the tiles stay
  equal to the final image. A blurry preview does not count.
- `exact_ms`: the same for 100% of the tiles.

An action is over when the picture has been still for 1 s and the viewer uses
less than 10% of one CPU core. Times have a resolution of one frame (8.3 ms).

If the picture is complete but the viewer stays busy, the action ends after 5 s
without a change (20 s for the map) and `busy_at_end` is set.

For actions made of several key presses, time starts at the last one. For
`search` it starts at the last letter of the word, because some viewers search
while you type and others wait for Return.

| Scenario | Action | Meaning |
|---|---|---|
| cold | open | start the viewer with its files and the document evicted from the page cache |
| warm | open | the same with everything cached |
| warm | goto | jump to a distant page |
| warm | next | next page, five times |
| warm | scroll | 30 wheel clicks, 16 ms apart; time from the last one |
| warm | zoom_in | one zoom step |
| warm | zoom_2x, zoom_deep | further steps, to about 2x and 8x fit width |
| warm | zoom_out | one step back |
| search | search | search from page 1 for a word that is only on page 3519 |

## Files

- `results.csv`: one row per action. `status` is `ok`, `unsupported`
  (format), `failed` (the viewer cannot do it, see `broken` in the metadata),
  `no_change`, `timeout`, `crashed`, `wrong_output` (the picture is not right)
  or `limited` (the viewer stopped zooming before the target). The last two
  have times, but they should not be compared with the others.
- `frames.jsonl`: for each action, every frame as `[ms, share of tiles equal
  to the final image]`.
- `metadata.json`: versions, hardware, document checksums, keys used.
- `shots/`: the final image of each action in the first repetition.

## Limits

- Only layout (continuous), fit to width and hidden side panels are set.
  Everything else is the viewer's default, including caches and prerendering.
- Each viewer starts from a profile that has been used twice with another
  document, so first-start work is not measured.
- Lektra also gets `layout.auto_resize`. Without it, it fits the page before the
  compositor has sized the window, and shows large pages too small.
- Sioyek reads the text of the whole document when it opens, so its search is
  fast but opening uses more CPU time.
- Zoom steps differ between viewers, so scales are only about equal. Some
  viewers limit the scale of large pages.
- A wheel click scrolls a different distance in each viewer.
- EPUB text is laid out by each viewer, so pages are not the same.
- "Cold" evicts files without root, so libraries that the running desktop
  uses stay in memory.
- Atril runs through XWayland: its zoom does nothing on native Wayland. Its
  page box always goes to page 1, so `goto` is `failed` and its `next` starts
  from the first page.
- Sioyek is a development build, the others are distribution packages.
- Results are for one machine.
