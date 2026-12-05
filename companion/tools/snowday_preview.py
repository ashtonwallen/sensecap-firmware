"""Renders what the Snow Day firmware shows by compiling firmware/snowday.h on the PC against small stubs of the
ESPHome and ESP-IDF headers, feeding it messages built by sensecap.snowday, and saving the frame buffer as a PNG.

Scenes: the real weather now, plus simulated ones (a snowy evening with the plow, a snowy morning with the
shovel, a sunny thaw, a summer afternoon, a rainy night, the hours page).

Needs clang++ (LLVM) on PATH. Run from companion/:
  uv run python tools/snowday_preview.py [--only name,...] [--out ../logs/previews]
"""
import argparse
import asyncio
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timedelta
from pathlib import Path
from zoneinfo import ZoneInfo

import httpx
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE, LOGS  # noqa: E402
from sensecap import snowday as sd  # noqa: E402

TZ = ZoneInfo(sd.TZ)

STUBS = {
    "esp_heap_caps.h": """#pragma once
#include <cstdlib>
#define MALLOC_CAP_SPIRAM 1
inline void *heap_caps_malloc(size_t n, int) { return malloc(n); }
""",
    "esphome/core/hal.h": """#pragma once
#include <cstdint>
namespace esphome {
inline uint32_t fake_ms = 0;
inline uint32_t millis() { return fake_ms; }
inline uint32_t micros() { return fake_ms * 1000u; }
}
""",
    "esphome/core/log.h": """#pragma once
#define ESP_LOGI(...) ((void) 0)
""",
    "esphome/components/display/display.h": """#pragma once
#include <cstdint>
namespace esphome { namespace display {
enum ColorBitness { COLOR_BITNESS_565 };
class Display { public: void draw_pixels_at(int, int, int, int, const uint8_t *, ColorBitness, bool) {} };
} }
""",
}

MAIN = r"""
#include "snowday.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
// usage: sim view total_s [at_s msgfile]... [snap at_s path]... [tap at_s]
int main(int argc, char **argv) {
  static esphome::display::Display panel;
  esphome::fake_ms = 2000;
  px::begin(&panel);
  snowday::init();
  struct Ev { double at; int kind; std::string arg; };
  std::vector<Ev> evs;
  double total = atof(argv[2]);
  for (int i = 3; i + 1 < argc; i++) {
    std::string a = argv[i];
    if (a == "snap") { evs.push_back({atof(argv[i + 1]), 1, argv[i + 2]}); i += 2; }
    else if (a == "tap") { evs.push_back({atof(argv[i + 1]), 2, ""}); i += 1; }
    else { evs.push_back({atof(argv[i]), 0, argv[i + 1]}); i += 1; }
  }
  double t = 0;
  while (t <= total + 1e-6) {
    for (auto &e : evs) {
      if (e.at < 0 || t + 1e-6 < e.at) continue;
      if (e.kind == 0) {
        std::ifstream f(e.arg, std::ios::binary);
        std::stringstream ss; ss << f.rdbuf();
        snowday::update(ss.str());
      } else if (e.kind == 2) {
        snowday::view = 1; snowday::view_ms = esphome::millis();
      } else {
        FILE *o = fopen(e.arg.c_str(), "wb");
        fwrite(px::buf, 2, 240 * 240, o);
        fclose(o);
      }
      e.at = -1;
    }
    snowday::frame();
    esphome::fake_ms += 80;
    t += 0.08;
  }
  return 0;
}
"""


def compile_sim(work: Path) -> Path:
    for name, body in STUBS.items():
        p = work / "stubs" / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(body, encoding="utf-8")
    (work / "main.cpp").write_text(MAIN, encoding="utf-8")
    exe = work / "sim.exe"
    cmd = ["clang++", "-std=c++17", "-O2", "-w", f"-I{work / 'stubs'}", f"-I{FIRMWARE}", str(work / "main.cpp"), "-o", str(exe)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout, r.stderr)
        raise SystemExit("compile failed")
    return exe


def to_png(raw: Path, png: Path):
    a = np.fromfile(raw, dtype=np.uint16).reshape(240, 240)
    r = ((a >> 11) & 31) * 255 // 31
    g = ((a >> 5) & 63) * 255 // 63
    b = (a & 31) * 255 // 31
    img = np.stack([r, g, b], -1).astype(np.uint8)
    Image.fromarray(img).resize((480, 480), Image.NEAREST).save(png)


# ---- simulated weather ---------------------------------------------------------------------------------------
def make_json(now: datetime, profile) -> dict:
    """Open-Meteo shaped data from profile(hours_from_now) -> (snow_cm, rain_mm, temp, cloud, wind, wcode)."""
    t0 = now.replace(minute=0, second=0, microsecond=0) - timedelta(hours=71)
    times, cols = [], {k: [] for k in ("temperature_2m", "snowfall", "rain", "showers", "precipitation", "snow_depth",
                                       "cloud_cover", "wind_speed_10m")}
    depth = 0.0
    for i in range(96):
        t = t0 + timedelta(hours=i)
        s, r, tc, cl, w, _ = profile((t - now).total_seconds() / 3600)
        depth = max(0.0, depth + s * 0.9 - max(0.0, tc) * 0.3)
        times.append(t.strftime("%Y-%m-%dT%H:%M"))
        for k, v in (("temperature_2m", tc), ("snowfall", s), ("rain", r), ("showers", 0), ("precipitation", r + s),
                     ("snow_depth", depth / 100), ("cloud_cover", cl), ("wind_speed_10m", w)):
            cols[k].append(v)
    s, r, tc, cl, w, code = profile(0)
    k = next(i for i, x in enumerate(times) if datetime.fromisoformat(x).replace(tzinfo=TZ) > now)
    return {
        "current": {"temperature_2m": tc, "apparent_temperature": tc - 0.4 * w, "relative_humidity_2m": 85,
                    "precipitation": (r + s) / 4, "rain": r / 4, "showers": 0, "snowfall": s / 4,
                    "snow_depth": cols["snow_depth"][k - 1], "weather_code": code, "cloud_cover": cl,
                    "wind_speed_10m": w, "wind_direction_10m": 315, "wind_gusts_10m": w * 1.7,
                    "visibility": 900 if s > 1.5 else 3000 if s > 0.3 else 20000},
        "hourly": {"time": times, **cols},
        "daily": {"time": [now.strftime("%Y-%m-%d")], "sunrise": [now.strftime("%Y-%m-%dT06:58")],
                  "sunset": [now.strftime("%Y-%m-%dT16:04")]},
    }


def storm(start_h, end_h, rate, temp, after_temp=None, wind=6.0):
    def p(h):
        snowing = start_h <= h < end_h
        t = temp if (after_temp is None or h < end_h) else after_temp
        return (rate if snowing else 0.0, 0.0, t, 100 if snowing else 30, wind if snowing else 3, 73 if snowing else 2)
    return p


def set_field(msg: str, idx: int, val) -> str:
    lines = msg.split("\n")
    f = lines[0].split("\t")
    f[idx] = str(val)
    lines[0] = "\t".join(f)
    return "\n".join(lines)


def scenes():
    out = {}
    # a December evening: steady heavy snow since mid-afternoon, plow due
    now = datetime(2026, 12, 10, 17, 40, tzinfo=TZ)
    j = make_json(now, storm(-5, 6, 2.2, -4.0))
    a, _ = sd.build(j, now.timestamp() - 1200)
    a = set_field(a[0], 32, 6.0)                       # the road before the plow
    b, rec = sd.build(j, now.timestamp())
    b = set_field(b[0], 40, f"{now.timestamp() - 30:.0f}")
    out["evening_snow"] = (rec, [(0, a), (14, b)], [12.0, 22.0, 25.0, 28.0, 40.0], None)
    # a morning with snow on the walk; the shopkeeper comes out
    now = datetime(2026, 12, 11, 9, 20, tzinfo=TZ)
    j = make_json(now, storm(-14, 2, 1.0, -6.0, wind=4))
    a, _ = sd.build(j, now.timestamp() - 900)
    b, rec = sd.build(j, now.timestamp())
    b = set_field(b[0], 41, f"{now.timestamp() - 20:.0f}")
    b = set_field(b, 30, 0.2)                           # the walk after shovelling
    out["morning_shovel"] = (rec, [(0, a[0]), (6, b)], [30.0], None)
    # a sunny thaw the afternoon after a storm
    now = datetime(2026, 12, 12, 13, 30, tzinfo=TZ)
    j = make_json(now, storm(-30, -16, 1.6, -5.0, after_temp=3.5, wind=3))
    j["current"].update(cloud_cover=10, weather_code=1, visibility=30000)
    b, rec = sd.build(j, now.timestamp())
    out["sunny_thaw"] = (rec, [(0, b[0])], [12.0], None)
    # summer afternoon
    now = datetime(2026, 7, 16, 15, 10, tzinfo=TZ)
    j = make_json(now, lambda h: (0, 0, 26, 20, 3, 1))
    j["daily"].update(sunrise=[now.strftime("%Y-%m-%dT05:12")], sunset=[now.strftime("%Y-%m-%dT20:22")])
    b, rec = sd.build(j, now.timestamp())
    out["summer"] = (rec, [(0, b[0])], [12.0], None)
    # rainy November night
    now = datetime(2026, 11, 3, 21, 15, tzinfo=TZ)
    j = make_json(now, lambda h: (0, 3.0 if h > -5 else 0, 8, 100, 5, 63))
    b, rec = sd.build(j, now.timestamp())
    out["rain_night"] = (rec, [(0, b[0])], [12.0], None)
    # the hours page during the evening storm
    out["evening_hours"] = (out["evening_snow"][0], out["evening_snow"][1], [6.0], 2.0)
    return out


async def real_scene():
    async with httpx.AsyncClient() as http:
        j = await sd.fetch(http)
    msgs, rec = sd.build(j)
    return rec, [(0, msgs[0])], [12.0], None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--out", default=str(LOGS / "previews"))
    args = ap.parse_args()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="snowday_"))
    exe = compile_sim(work)
    all_scenes = {"real_now": asyncio.run(real_scene()), **scenes()}
    only = [s for s in args.only.split(",") if s]
    for name, (rec, msgs, snaps, tap) in all_scenes.items():
        if only and name not in only:
            continue
        cmd = [str(exe), "0", str(max(snaps) + 0.1)]
        for i, (at, m) in enumerate(msgs):
            p = work / f"{name}_{i}.txt"
            p.write_text(m, encoding="utf-8", newline="\n")
            cmd += [str(at), str(p)]
        if tap is not None:
            cmd += ["tap", str(tap)]
        raws = []
        for k, at in enumerate(snaps):
            raw = work / f"{name}_{k}.raw"
            cmd += ["snap", str(at), str(raw)]
            raws.append(raw)
        subprocess.run(cmd, check=True)
        for k, raw in enumerate(raws):
            png = out / (f"snowday_{name}.png" if len(raws) == 1 else f"snowday_{name}_{k}.png")
            to_png(raw, png)
            print(png, {k: v for k, v in rec.items() if k in ("temp", "snow_cmh", "roof", "walk", "road", "bank", "plows24")})
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
