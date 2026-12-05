"""Snowflakes: flake list, groups, card, snow check and the print isolation (no network)."""
import numpy as np
import pytest
from PIL import Image, ImageDraw

sf = pytest.importorskip("sensecap.snowflakes")
from sensecap import picrelay  # noqa: E402


def test_list_and_groups():
    src = sf.Snowflakes()
    assert len(src.slots) == len(sf.FLAKES) == 55
    assert len(set(src.slots)) == len(src.slots)
    assert [g[0] for g in src.groups] == ["STELLAR", "LAMELLAR", "TABULAR + GRANULAR"]
    assert sum(g[3] for g in src.groups) == len(src.slots)
    for name, _, first, n in src.groups:   # each group holds only its kinds
        kinds = {sf.group_of_kind(src.flakes[i][1]) for i in range(first, first + n)}
        assert len(kinds) == 1
    assert len(src.slots) <= 64   # PIC_MAXSLOT in snowflakes.h


def test_order_holds_next_in_list_and_group_neighbours():
    src = sf.Snowflakes()
    _, _, first, n = src.groups[0]
    last = first + n - 1
    order = src.order(last)
    assert order[0] == last and order[1] == last + 1           # the next flake in list order (next group)
    assert first in order[:4]                                  # the group wraps round for swipes
    assert sorted(order) == list(range(len(src.slots)))


def test_card_fits_and_reads_plainly():
    shot = sf.make_shot(("1083", "Stellar", "SIA2013-09125", False), Image.new("RGB", (10, 10)))
    lines = picrelay.card_lines(shot)
    assert lines[0] == ("T", "SNOWFLAKE NO. 1083")
    assert ("S", "STELLAR") in lines and ("S", "WILSON A. BENTLEY, JERICHO, VERMONT") in lines
    assert lines[-1][0] == "C" and "SIA2013-09125" in " ".join(t for k, t in lines if k == "C")
    assert len(lines) <= picrelay.MAX_LINES
    assert shot.name == "STELLAR NO. 1083" and shot.place == "C. 1890"
    plain = sf.make_shot(("342", "", "SIA2008-1394", True), Image.new("RGB", (10, 10)))
    assert ("S", "CIRCA 1890, ALBUMEN PRINT") in picrelay.card_lines(plain)


def test_snowing():
    assert sf.snowing({"snowfall": 0.2, "weather_code": 3})
    assert sf.snowing({"snowfall": 0, "weather_code": 73})
    assert not sf.snowing({"snowfall": 0.0, "weather_code": 61})
    assert not sf.snowing({})
    assert not sf.snowing({"snowfall": None, "weather_code": None})


def test_snow_line_on_every_card():
    src = sf.Snowflakes()
    assert src.card_subs(0) == []
    src.snow = True
    assert src.card_subs(5) == ["SNOWING IN PORTLAND"]


def _fake_print(arm_to_edge=False):
    """A pale mount with a dark disc running off the bottom edge and a bright six-armed flake inside."""
    im = Image.new("L", (600, 520), 225)
    d = ImageDraw.Draw(im)
    d.ellipse((90, 60, 510, 560), fill=30)          # runs off the bottom: mount corners stay inside the hull
    cx, cy = 300, 300
    for k in range(6):
        a = np.pi / 3 * k
        r = 200 if arm_to_edge and k == 0 else 120
        d.line((cx, cy, cx + r * np.cos(a), cy + r * np.sin(a)), fill=240, width=14)
    d.text((20, 480), "342", fill=0)
    return im.convert("RGB")


def test_isolate_puts_the_flake_on_black():
    out = sf.isolate(_fake_print())
    a = np.asarray(out.convert("L"), dtype=np.float32)
    assert out.size[0] == out.size[1]
    h = a.shape[0]
    corners = [a[:8, :8], a[:8, -8:], a[-8:, :8], a[-8:, -8:]]
    assert max(float(c.mean()) for c in corners) < 20       # no mount paper left
    centre = a[h // 2 - 4: h // 2 + 4, h // 2 - 4: h // 2 + 4]
    assert float(centre.mean()) > 180                         # the flake, bright, in the middle
    ys, xs = np.nonzero(a > 128)
    assert abs((ys.min() + ys.max()) / 2 - h / 2) < h * 0.06 and abs((xs.min() + xs.max()) / 2 - h / 2) < h * 0.06
