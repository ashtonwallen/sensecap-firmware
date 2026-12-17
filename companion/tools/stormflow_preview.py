"""Renders what the Storm Flow firmware would show, from logs/stormflow_cache.json, with flow_preview.py's mirror
of flow.h / flowfw.h plus Storm Flow's particle rule (three in four particles retire over dry nodes).

Run (after `python -m sensecap.stormflow --print --once --view N`):
  uv run python tools/stormflow_preview.py [--view N] [--step S] [--frames 160] [--out file.png]
"""
import argparse
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import flow_preview as fp  # noqa: E402
from sensecap import flowfeed as ff, stormflow  # noqa: E402

fp.STYLES["stormflow"] = dict(unit=1.0, k=fp.kfun(0.2, 1.0, 0.7), still=0.5, cls="pick", gamma=1.2, decay=1,
                              marks={1: "SNOW", 4: "RAIN", 7: "MIX"}, legend_unit="")


class StormSim(fp.Sim):
    def step(self):
        live = self.age < self.life
        c = fp.pick(self.a, self.x, self.y, self.phase).astype(int) & 7
        dry = live & (c == 0) & (self.phase % 4 != 0)
        self.age[dry] = self.life[dry]
        super().step()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--view", type=int, default=0)
    ap.add_argument("--step", type=int, default=0)
    ap.add_argument("--frames", type=int, default=160)
    ap.add_argument("--out")
    a = ap.parse_args()
    stormflow.restore(ff.Store(stormflow.FEED))
    fp.Sim = StormSim
    fp.render("stormflow", a.view, a.step, a.frames, a.out)


if __name__ == "__main__":
    main()
