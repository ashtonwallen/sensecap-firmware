"""Pictures of the Night Lights firmware (firmware/nightlights.h) run on the PC with real nights.
First, from companion/:  uv run python -m sensecap.nightlights --dump ../logs/nightlights/dump --place korea darwin
Then:  uv run python tools/nightlights_preview.py DUMPDIR OUTDIR FIRST NEXT [shot ...]   (no shot: all of them)
FIRST is one of the dumped places and NEXT, dumped too, the one the screen shows after it (19 further down the list)."""
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fw_sim  # noqa: E402
from sensecap import FIRMWARE  # noqa: E402
from sensecap.nightlights import PLACES, status_message  # noqa: E402

A, B = "A", "B"             # every picture of the first place; of the next
ONE = "ONE"                 # the first place's newest night alone
SUMMER = "SUMMER"           # its maps alone, as where it doesn't get dark
SHOTS = {
    "waiting": [],
    "loading": ["PLACES", "STATUS", "run 300"],
    "source": ["PLACES", "TROUBLE", "run 300"],
    "one": ["PLACES", "STATUS", ONE, "run 2500"],
    "night": ["PLACES", "STATUS", A, "run 2500"],
    "dissolve": ["PLACES", "STATUS", A, "run 20900"],
    "map": ["PLACES", "STATUS", A, "run 8000"],
    "old": ["PLACES", "STATUS", A, "run 12500"],
    "week": ["PLACES", "STATUS", A, "run 22500"],
    "facts": ["PLACES", "STATUS", A, "run 900", "tap 240 200", "run 300"],
    "mapfacts": ["PLACES", "STATUS", A, "run 8000", "tap 240 200", "run 300"],
    "drag": ["PLACES", "STATUS", A, "run 900", "drag 150 450"],
    "sweep": ["PLACES", "STATUS", A, B, "run 900", "swipe 400 200 100 200", "run 800"],
    "swept": ["PLACES", "STATUS", A, B, "run 900", "swipe 400 200 100 200", "run 3000"],
    "other": ["PLACES", "STATUS", A, "run 900", "swipe 400 200 100 200", "run 500"],
    "groups": ["PLACES", "STATUS", A, "run 900", "hold 240 200"],
    "places": ["PLACES", "STATUS", A, "run 900", "hold 240 200", "tap 240 30"],
    "settings": ["PLACES", "STATUS", A, "run 900", "hold 240 200", "tap 240 440"],
    "brief": ["PLACES", "STATUS", A, "run 900", "hold 240 200", "tap 240 440", "tap 400 430", "hold 240 200", "run 20900"],
    "summer": ["PLACES", "STATUS", SUMMER, "run 2500"],
    "silent": ["PLACES", "STATUS", A, "run 250000"],
}


def main():
    dump, out, first, after = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], sys.argv[4]
    out.mkdir(parents=True, exist_ok=True)
    place = {p.key: i for i, p in enumerate(PLACES)}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        fw_sim.MAIN = fw_sim.MAIN.replace('else if (cmd == "snap")', """else if (cmd == "drag") {
      int x, y; sc >> x >> y; px::touch_down(x, y); run(300);
    } else if (cmd == "want") {
      sc >> nightlights::want >> nightlights::after;
    } else if (cmd == "all") {
      std::string p; sc >> p;
      std::ifstream f(p, std::ios::binary);
      for (std::string m; std::getline(f, m, '\\0');) nightlights::update(m);
    } else if (cmd == "snap")""")
        exe = fw_sim.compile_sim(work, FIRMWARE, "nightlights.h", "nightlights", frame_ms=20, report=True)
        (work / "status.txt").write_text(status_message(place[first]), encoding="utf-8")
        (work / "trouble.txt").write_text(status_message(place[first], "NO SOURCE"), encoding="utf-8")
        want = f"want {place[first]} {place[after]}"

        def pictures(key, n):
            return [f"msg {dump / (key + '-set.txt')}", *(f"all {dump / f'{key}-{i}.txt'}" for i in range(n))]
        # the set without its nights, and its two maps, which were sent after the newest night, numbered anew
        rows = (dump / f"{first}-set.txt").read_text(encoding="utf-8").split("\n")
        head = rows[0].split("\t")
        head[3] = "NO DARK NIGHTS"
        (work / "summer.txt").write_text("\n".join(["\t".join(head), *rows[-2:]]), encoding="utf-8", newline="\n")
        for i in (0, 1):
            m = (dump / f"{first}-{i + 1}.txt").read_text(encoding="utf-8")
            (work / f"summer{i}.txt").write_text(m.replace(f"D\t{head[1]}\t{len(rows) - 3 + i}\t", f"D\t{head[1]}\t{i}\t"),
                                                 encoding="utf-8", newline="\n")
        means = {SUMMER: [f"msg {work / 'summer.txt'}", *(f"all {work / f'summer{i}.txt'}" for i in (0, 1))],
                 "PLACES": [f"msg {dump / 'places.txt'}", want], "STATUS": [f"msg {work / 'status.txt'}"],
                 "TROUBLE": [f"msg {work / 'trouble.txt'}"], ONE: pictures(first, 1), A: pictures(first, 9), B: pictures(after, 3)}
        for name in sys.argv[5:] or SHOTS:
            t0 = time.time()
            steps = [x for s in SHOTS[name] for x in means.get(s, [s])]
            text = fw_sim.run_script(exe, work, [want, "run 200", *steps, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, text.strip(), f"{time.time() - t0:.1f} s")


if __name__ == "__main__":
    main()
