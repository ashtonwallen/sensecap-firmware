"""Pictures of the Webb Now firmware (firmware/webbnow.h) run on the PC with real data.
First, from companion/:  uv run python -m sensecap.webbnow --print --once --dump ../logs/webbnow_dump.txt
(--at 2026-12-31T05:00 gives another moment). Then:
  uv run python tools/webbnow_preview.py OUTDIR [--data FILE] [shot ...]     no shot: all of them
The simulated panel keeps only what the firmware sends it, so a strip forgotten in a transition shows.

The instruments' fields (sensecap/data/webbnow_apertures.json) also come from here, when STScI changes them:
  uv run --no-project --with pysiaf --with setuptools python tools/webbnow_preview.py --apertures"""
import json
import re
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent

# name -> what happens after the data has arrived
SHOTS = {
    "map": ["run 4000"],
    "grow": ["run 13700"],
    "wide": ["run 19000"],
    "wipe": ["run 28000"],
    "wide_ir": ["run 35000"],
    "close": ["run 48000"],
    "close_ir": ["run 64000"],
    "shrink": ["run 92800"],
    "card": ["run 3000", "tap 240 240", "run 1500"],
    "menu": ["run 3000", "hold 240 240", "run 1500"],
    "close_only": ["run 3000", "hold 240 240", "run 1500", "tap 400 90", "run 1500", "tap 30 450", "run 6000"],
    "next": ["run 3000", "swipe 400 240 100 240", "run 6000"],
    "next_wide": ["run 3000", "swipe 400 240 100 240", "run 20000"],
    "next_close": ["run 3000", "swipe 400 240 100 240", "run 48000"],
    "later": ["run 3000"] + ["swipe 400 240 100 240", "run 1200"] * 5 + ["run 3000"],
    "before": ["run 3000", "swipe 100 240 400 240", "run 5000"],
}


def simulate(out: Path, data: Path, shots: list[str]):
    sys.path.insert(0, str(HERE.parent))
    sys.path.insert(0, str(HERE))
    import fw_sim
    from sensecap import FIRMWARE
    fw_sim.STUBS["esphome/components/display/display.h"] = """#pragma once
#include <cstdint>
#include <cstdlib>
namespace esphome { namespace display {
enum ColorBitness { COLOR_BITNESS_565 };
inline uint16_t shown[480 * 480];
class Display { public:
  void draw_pixels_at(int x, int y, int w, int h, const uint8_t *p, ColorBitness, bool) {
    if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > 480 || y + h > 480) abort();
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++, p += 2) shown[(y + j) * 480 + x + i] = p[0] << 8 | p[1];
  }
};
} }
"""
    fw_sim.MAIN = fw_sim.MAIN.replace("fwrite(px::buf,", "fwrite(esphome::display::shown,")
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        msgs = []
        for i, m in enumerate(data.read_text(encoding="utf-8").split("\n====\n")):
            (work / f"m{i}.txt").write_text(m, encoding="utf-8", newline="\n")
            msgs.append(f"msg {work / f'm{i}.txt'}")
        lines_only = [m for m, t in zip(msgs, data.read_text(encoding="utf-8").split("\n====\n")) if not t.startswith("p\t")]
        exe = fw_sim.compile_sim(work, FIRMWARE, "webbnow.h", "webbnow", frame_ms=33, report=True)
        for name in shots or [*SHOTS, "waiting", "no_pictures"]:
            first = [] if name == "waiting" else lines_only if name == "no_pictures" else msgs
            steps = ["run 3000"] if name in ("waiting", "no_pictures") else SHOTS[name]
            told = fw_sim.run_script(exe, work, ["run 200", *first, *steps, f"snap {work / 'p.raw'}", "report"])
            fw_sim.to_png(work / "p.raw", out / f"{name}.png")
            print(name, told.strip())


def bake_apertures():
    """Corners of every field the companion knows, on the telescope's V2, V3 axes, from STScI's aperture files."""
    import pysiaf
    siaf = {i: pysiaf.Siaf(i) for i in ("NIRCam", "MIRI", "NIRSpec", "NIRISS", "FGS")}

    def corners(i, n):
        a = siaf[i][n]
        try:
            x, y = a.corners("tel")
        except Exception:          # slits and integral-field units only have corners on their own axes
            x, y = a.idl_to_tel([a.XIdlVert1, a.XIdlVert2, a.XIdlVert3, a.XIdlVert4],
                                [a.YIdlVert1, a.YIdlVert2, a.YIdlVert3, a.YIdlVert4])
        return [[round(float(p), 2), round(float(q), 2)] for p, q in zip(x, y)][:4]

    def ref(i, n):
        return [round(float(siaf[i][n].V2Ref), 2), round(float(siaf[i][n].V3Ref), 2)]
    out = {}

    def add(key, i, at, *parts):
        a = siaf[i][at]
        out[key] = {"ref": ref(i, at), "axes": [int(a.VIdlParity), round(float(a.V3IdlYAngle), 2)],
                    "polys": [corners(i, p) for p in parts or [at]]}
    a, b = ([f"NRC{m}{k}_FULL" for k in (1, 2, 3, 4)] for m in "AB")
    add("NRC_ALL", "NIRCam", "NRCALL_FULL", *a, *b)
    add("NRC_A", "NIRCam", "NRCAS_FULL", *a)
    add("NRC_B", "NIRCam", "NRCBS_FULL", *b)
    add("NRC_WFSC", "NIRCam", "NRCA3_FP1", *a)
    add("NRC_LW_ALL", "NIRCam", "NRCALL_FULL", "NRCA5_FULL", "NRCB5_FULL")
    for m in "AB":
        add(f"NRC_LW_{m}", "NIRCam", f"NRC{m}5_FULL")
        for s in ("SUB160", "SUB320", "SUB640"):
            add(f"NRC_{m}_{s}", "NIRCam", f"NRC{m}S_FULL", *(f"NRC{m}{k}_{s}" for k in (1, 2, 3, 4)))
    for s in ("SUB64P", "SUB160P", "SUB400P"):
        add(f"NRC_A_{s}", "NIRCam", f"NRCA3_{s}")
        add(f"NRC_B_{s}", "NIRCam", f"NRCB1_{s}", f"NRCB1_{s}", f"NRCB5_{s}")
    add("NRC_B_FULLP", "NIRCam", "NRCB1_FULLP", "NRCB1_FULLP", "NRCB5_FULLP")
    for s in (64, 128, 256):
        add(f"NRC_GTS_{s}", "NIRCam", f"NRCA5_GRISM{s}_F322W2")
    add("NRC_GTS_FULL", "NIRCam", "NRCA5_GRISM_F322W2")
    for k, n in (("MASKA210R", "NRCA2_MASK210R"), ("MASKA335R", "NRCA5_MASK335R"), ("MASKA430R", "NRCA5_MASK430R"),
                 ("MASKASWB", "NRCA4_MASKSWB"), ("MASKALWB", "NRCA5_MASKLWB")):
        add("NRC_" + k, "NIRCam", n)
    add("MIR_FULL", "MIRI", "MIRIM_ILLUM")
    for s in ("BRIGHTSKY", "SUB256", "SUB128", "SUB64", "SLIT"):
        add("MIR_" + s, "MIRI", "MIRIM_" + s)
    for s in ("", "_IP", "_IPS"):
        add("MIR_SLITLESS" + s, "MIRI", "MIRIM_SLITLESSPRISM" + s)
    for s in ("1065", "1140", "1550", "LYOT"):
        add("MIR_C" + s, "MIRI", "MIRIM_CORON" + s)
    add("MIR_MRS", "MIRI", "MIRIFU_CHANNEL1A", "MIRIFU_CHANNEL1A", "MIRIFU_CHANNEL4A")
    add("NRS_MSA", "NIRSpec", "NRS_FULL_MSA", *(f"NRS_FULL_MSA{k}" for k in (1, 2, 3, 4)))
    add("NRS_IFU", "NIRSpec", "NRS_FULL_IFU")
    for s in ("S200A1", "S200A2", "S400A1", "S1600A1", "S200B1"):
        add("NRS_" + s, "NIRSpec", f"NRS_{s}_SLIT")
    for k, n in (("FULL", "NIS_CEN"), ("AMI", "NIS_AMI1"), ("SOSS", "NIS_SUBSTRIP256"), ("SOSS96", "NIS_SUBSTRIP96")):
        add("NIS_" + k, "NIRISS", n)
    add("FGS_1", "FGS", "FGS1_FULL")
    add("FGS_2", "FGS", "FGS2_FULL")
    refs = {n: ref("NIRCam", n) for n in siaf["NIRCam"].apernames
            if re.fullmatch(r"NRC(ALL|[AB]S|[AB][1-5])_(FULL|FULLP|SUB\d+P?)", n)}
    told = (f"Aperture corners (arcseconds on the telescope's V2, V3 axes) from STScI's instrument aperture files, "
            f"{pysiaf.JWST_PRD_VERSION}, read with pysiaf: tools/webbnow_preview.py --apertures")
    path = HERE.parent / "sensecap" / "data" / "webbnow_apertures.json"
    path.write_text(json.dumps({"from": told, "apertures": out, "refs": refs}, separators=(",", ":")) + "\n",
                    encoding="utf-8", newline="\n")
    print(f"{path.name}: {len(out)} fields, {pysiaf.JWST_PRD_VERSION}")


def main():
    args = sys.argv[1:]
    if "--apertures" in args:
        return bake_apertures()
    data = HERE.parents[1] / "logs" / "webbnow_dump.txt"
    if "--data" in args:
        i = args.index("--data")
        data, args = Path(args[i + 1]), args[:i] + args[i + 2:]
    simulate(Path(args[0]), data, args[1:])


if __name__ == "__main__":
    main()
