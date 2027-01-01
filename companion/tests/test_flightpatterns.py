"""Flight Patterns (sensecap/flightpatterns.py and firmware/flightpatterns.h): reading OpenSky's answers, keeping to its
allowance, joining snapshots into flights, and the screen playing them. No network. The firmware half is compiled on
the PC with clang++ and skipped without it."""
import asyncio
import shutil
import subprocess
import sys
import time
from pathlib import Path

import httpx
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import flightpatterns_preview as preview  # noqa: E402
from sensecap import flightpatterns as fp  # noqa: E402

NOW = int(time.time()) // 60 * 60
EUROPE, ATLANTIC, POLAR, WORLD = 0, 3, 10, 11


@pytest.fixture(scope="module")
def ground():
    return fp.Ground()


def state(icao="39de4f", call="TVF91WA ", t=NOW, lon=4.0, lat=47.4, alt=9000, gnd=False, gs=230.0, trk=90.0, vr=0.0, cat=0, seen=None):
    return [icao, call, "France", t if seen is None else seen, t, lon, lat, alt, gnd, gs, trk, vr, None, alt, "1000", False, 0, cat]


def snaps(*planes):
    """{time: rows} from (time, state arguments) pairs."""
    out = {}
    for t, kw in planes:
        out.setdefault(t, []).append(state(t=t, **kw))
    return {t: fp.parse({"time": t, "states": rows})[1] for t, rows in out.items()}


def leg_ends(fl, k=0):
    L = fl.legs
    i = np.array([k])
    def ll(p):
        return float(np.degrees(np.arcsin(p[0, 2]))), float(np.degrees(np.arctan2(p[0, 1], p[0, 0])))
    return L.ta[k], ll(L.at(i, L.ta[i])), L.tb[k], ll(L.at(i, L.tb[i])), int(L.est[k])


# ---- reading the source -----------------------------------------------------------------------------------
def test_parse_keeps_airliners_only():
    rows = [state(), state(icao="a1", call="N123AB"), state(icao="a2", call=""), state(icao="a3", call=None),
            state(icao="a4", cat=8), state(icao="a5", lat=None), state(icao="a6", gs=None), state(icao="a7", alt=None),
            state(icao="zz"), [], None, state(icao="a8", seen=NOW - 900), state(icao="a9", gnd=True, gs=0.0, alt=None)]
    rows[7][13] = None
    t, a = fp.parse({"time": NOW, "states": rows})
    assert t == NOW
    assert sorted(a["icao"]) == sorted([0x39DE4F, 0xA9])
    assert a[a["icao"] == 0x39DE4F]["call"][0] == b"TVF91WA"


def test_parse_moves_old_positions_up_to_date():
    _, a = fp.parse({"time": NOW, "states": [state(seen=NOW - 100, gs=250.0, trk=0.0)]})
    assert a["lat"][0] == pytest.approx(47.4 + 25 / 111.2, abs=0.005)


@pytest.mark.parametrize("doc", [{"time": NOW, "states": None}, {"time": NOW, "states": []}, {"time": NOW}])
def test_parse_empty(doc):
    assert len(fp.parse(doc)[1]) == 0


def test_history_survives_a_damaged_file_and_forgets_old_ones(tmp_path):
    h = fp.History(tmp_path)
    good = snaps((NOW, {}))[NOW]
    h.add(NOW, good)
    (tmp_path / f"{NOW - 600}.npz").write_bytes(b"not a zip")
    h.add(NOW - fp.KEEP - 100, good)
    again = fp.History(tmp_path)
    assert list(again.snaps) == [NOW]
    assert again.snaps[NOW]["icao"][0] == 0x39DE4F
    assert not (tmp_path / f"{NOW - fp.KEEP - 100}.npz").exists()


def ask(src, answer):
    async def go():
        async with httpx.AsyncClient(transport=httpx.MockTransport(answer)) as http:
            return await src.fetch(http)
    return asyncio.run(go())


def answer(states, left=300, status=200, **headers):
    def reply(request):
        assert request.url.host == "opensky-network.org" and "@" not in request.headers["User-Agent"]
        return httpx.Response(status, json={"time": int(time.time()), "states": states},
                              headers={"X-Rate-Limit-Remaining": str(left), **headers})
    return reply


def test_steady_pace_stays_inside_the_allowance():
    assert 86400 / fp.EVERY * fp.COST <= 0.75 * 400


def test_fetch_and_pace(tmp_path):
    h = fp.History(tmp_path / "h")
    src = fp.Source(h, tmp_path / "q.json")
    now = time.time()
    assert src.due_at(now) <= now                                  # nothing yet: ask at once
    assert ask(src, answer([state(t=int(now))]))
    assert src.left == 300 and len(h.snaps) == 1
    assert src.due_at(now) == pytest.approx(src.asked + fp.WARM_EVERY)
    for k in range(1, 5):
        h.snaps[int(now) - k * 600] = h.snaps[h.last]
    assert src.pace(now) == fp.EVERY
    src.left = fp.SLOW_BELOW - 1
    assert src.pace(now) == 2 * fp.EVERY
    src.left = fp.STOP_BELOW - 1
    assert src.pace(now) == 3600
    # a restart right after a request does not ask again
    assert fp.Source(h, tmp_path / "q.json").due_at(now) >= src.asked + fp.EVERY


def test_used_up_allowance_waits_as_told(tmp_path):
    src = fp.Source(fp.History(tmp_path / "h"), tmp_path / "q.json")
    assert not ask(src, answer([], left=0, status=429, **{"X-Rate-Limit-Retry-After-Seconds": "7200"}))
    assert src.due_at(time.time()) >= time.time() + 7100
    assert fp.Source(src.hist, tmp_path / "q.json").due_at(time.time()) >= time.time() + 7100


def test_failures_back_off(tmp_path):
    src = fp.Source(fp.History(tmp_path / "h"), tmp_path / "q.json")
    waits = []
    for reply in (answer([], status=503), answer([]), lambda r: httpx.Response(200, text="<html>"), answer([], status=403)):
        assert not ask(src, reply)
        waits.append(src.due_at(time.time()) - src.asked)
    assert waits == [120, 240, 480, 960]
    assert fp.status_message(0, src.hist, src, False, NOW).endswith("\tNO ANSWER FROM OPENSKY")


# ---- flights ----------------------------------------------------------------------------------------------
def test_two_snapshots_make_one_curve(ground):
    fl = fp.trace(snaps((NOW - 1200, dict(lon=4.0)), (NOW, dict(lon=7.65))), ground)
    L = fl.legs
    k = int(np.flatnonzero((L.ta == NOW - 1200) & (L.tb == NOW))[0])
    ta, a, tb, b, est = leg_ends(fl, k)
    assert a == pytest.approx((47.4, 4.0), abs=0.01) and b == pytest.approx((47.4, 7.65), abs=0.01) and est == 0
    # and it glides on from the newest at its own speed
    k = int(np.flatnonzero(L.ta == NOW)[0])
    _, a, tb, b, est = leg_ends(fl, k)
    km = float(fp.angle(fp.unit(*a), fp.unit(*b))) * fp.R
    assert est == 0 and km == pytest.approx(0.230 * (tb - NOW), rel=0.02)


def test_an_impossible_jump_is_not_joined(ground):
    fl = fp.trace(snaps((NOW - 1200, dict(lon=-100.0)), (NOW, dict(lon=7.0))), ground)
    assert not ((fl.legs.ta == NOW - 1200) & (fl.legs.tb == NOW)).any()


def test_the_ocean_gap_is_filled_and_marked(ground):
    pts = [(NOW - 7200, dict(lon=-52.0, lat=50.0, trk=80.0))] + [(NOW - 6000 + k * 1200, dict(icao="bb", lon=10.0 + k)) for k in range(6)]
    lost = fp.trace(snaps(*pts), ground)
    L = lost.legs
    k = np.flatnonzero(L.est == 1)
    assert len(k) == 1 and L.tb[k[0]] - L.ta[k[0]] > 2 * 3600     # carried on over the sea
    found = fp.trace(snaps(*pts, (NOW, dict(lon=-28.0, lat=52.0, trk=95.0))), ground)
    L = found.legs
    k = np.flatnonzero(L.est == 1)
    assert len(k) == 1 and (L.ta[k[0]], L.tb[k[0]]) == (NOW - 7200, NOW)


def test_a_descending_plane_ends_at_its_airport(ground):
    # 60 km east of Frankfurt, heading west, 3000 m and going down
    fl = fp.trace(snaps((NOW, dict(lon=9.4, lat=50.03, trk=270.0, alt=3000, vr=-7.0, gs=140.0))), ground)
    k = int(np.flatnonzero(fl.legs.ta == NOW)[0])
    _, _, tb, b, _ = leg_ends(fl, k)
    assert b == pytest.approx((50.03, 8.56), abs=0.05)
    assert 300 < tb - NOW < 1200 and fl.legs.hb[k] == 0


def test_the_busiest_airport_is_the_one_flown_to(ground):
    # four planes coming down towards Paris CDG from the north pass closer to Beauvais, 50 km further out
    code = {c: i for i, c in enumerate(ground.code)}
    lat, lon = (float(np.degrees(x)) for x in (np.arcsin(ground.at[code["CDG"]][2]), np.arctan2(*ground.at[code["CDG"]][[1, 0]])))
    fl = fp.trace(snaps(*[(NOW, dict(icao=f"a{k}", call=f"AFR{k}", lat=lat + 0.42 + k / 50, lon=lon - 0.1, trk=170.0, alt=2400, vr=-6.0, gs=130.0))
                          for k in range(4)]), ground)
    assert fp.tally(fl, fp.REGIONS[EUROPE], ground, NOW) == (4, "PARIS CDG 4")


def test_long_gaps_cut_the_replay():
    s = fp.spans(np.array([0, 1200, 2400, 20000, 21200.0]) + NOW)
    assert [(a - NOW, d, f) for a, d, f in s] == [
        (-fp.BEFORE, fp.BEFORE, 2), (0, 1200, 0), (1200, 1200, 0), (20000 - fp.BEFORE, fp.BEFORE, 2), (20000, 1200, 0),
        (21200, fp.AHEAD, 1)]


def test_thinning_keeps_the_newest():
    assert fp.thin([1, 2, 3, 4, 5, 6], 2) == [2, 4, 6]


# ---- what goes to the screen --------------------------------------------------------------------------------
def unpack(s):
    w = np.frombuffer(s.data, "<u4").reshape(-1, 3)
    xy = lambda v: ((v & 4095) / 4 - 272, (v >> 12 & 4095) / 4 - 272)  # noqa: E731
    return xy(w[:, 0]), xy(w[:, 1])


@pytest.mark.parametrize("view", range(len(fp.REGIONS)))
def test_projection_runs_both_ways(view):
    r = fp.REGIONS[view]
    x, y = np.meshgrid([20.0, 240.0, 460.0], [100.0, 208.0, 390.0])
    p, on = r.unproject(x, y)
    a, b, _ = r.project(p)
    assert on.all() and np.allclose(a, x, atol=0.01) and np.allclose(b, y, atol=0.01)


def test_slices_join_up(ground):
    fl = fp.trace(snaps(*[(NOW - 1200 * k, dict(lon=12.0 - 3.65 * k)) for k in range(4)]), ground)
    s = fp.slices(fl, fp.REGIONS[EUROPE], 24, ground)
    assert [x.flags for x in s] == [2, 0, 0, 0, 1]
    for a, b in zip(s, s[1:]):
        assert a.t0 + a.dur == b.t0
        (_, (x1, y1)), ((x0, y0), _) = unpack(a), unpack(b)
        assert abs(x1[0] - x0[0]) <= 0.5 and abs(y1[0] - y0[0]) <= 0.5
    assert s[-1].count == 1


def test_messages_fit_and_ids_follow_content(ground):
    rng = np.random.default_rng(1)
    def sky(t, shift):
        return [(t, dict(icao=f"{i + 1:x}", call=f"DLH{i}", lon=float(-8 + 30 * rng.random() * 0 + 30 * (i % 97) / 97 + shift),
                         lat=float(37 + 22 * (i % 89) / 89))) for i in range(3200)]
    fl = fp.trace(snaps(*sky(NOW - 1200, 0), *sky(NOW, 3.0)), ground)
    s = fp.slices(fl, fp.REGIONS[EUROPE], 24, ground)
    msgs = [m for x in s for m in fp.slice_messages(0, x)]
    assert max(map(len, msgs)) < 12 * 1024 and len(msgs) > len(s)
    again = fp.slices(fl, fp.REGIONS[EUROPE], 24, ground)
    assert [x.id for x in s] == [x.id for x in again] and len({x.id for x in s}) == len(s)


def test_wide_views_shrink_to_the_screens_memory(tmp_path, ground):
    h = fp.History(tmp_path)
    for k in range(8):
        h.snaps[NOW - 1200 * k] = snaps(*[(NOW, dict(icao=f"{i + 1:x}", call=f"DLH{i}", lon=i / 10 - 3.65 * k)) for i in range(500)])[NOW]
    h.snaps = dict(sorted(h.snaps.items()))
    play = fp.Player(h, ground)
    play.refresh(fp.Report(view=WORLD, room=4000, boot="1"))
    full, n = play.size(), len(play.sl)
    play.refresh(fp.Report(view=WORLD, room=(full * 2 // 3 + 250_000) // 1024, boot="2"))
    assert play.every == 2 and play.size() < full and len(play.sl) < n
    play.refresh(fp.Report(view=WORLD, room=(full // 6 + 250_000) // 1024, boot="3"))
    assert play.sl[-1].flags & 1 and play.sl[0].flags & 2      # only the newest hours are left


@pytest.mark.parametrize("text", ["", "v99", "vx l1", "v1 l9", "v1 k12"])
def test_odd_reports_are_ignored(text):
    r = fp.Report.read(text)
    assert r is None or (r.view == 0 and not r.boot)


def test_card(ground):
    fl = fp.trace(snaps((NOW - 1200, dict(call="DLH400", lon=4.0)), (NOW, dict(call="DLH400", lon=7.65))), ground)
    s = fp.slices(fl, fp.REGIONS[EUROPE], 24, ground)
    kind, name, who, facts, where = fp.card_message(fl, s, s[1].id, 0).split("\t")
    assert (kind, name, who, facts) == ("T", "DLH400", "LUFTHANSA", "29,500 FT   514 MPH")
    assert where == f"{s[1].id}:0,{s[2].id}:0"
    assert fp.card_message(fl, s, 12345, 0) is None and fp.card_message(fl, s, s[1].id, 99) is None


def test_text_is_drawable(ground):
    chars = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:-+/'%()>"
    words = [r.name + r.zone for r in fp.REGIONS] + list(fp.AIRLINES.values()) + ground.city + ground.code
    assert not {c for w in words for c in w.upper() if c not in chars}


# ---- the firmware ----------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def sim(tmp_path_factory, ground):
    if not shutil.which("clang++"):
        pytest.skip("clang++ not found")
    d = tmp_path_factory.mktemp("sim")
    exe = preview.build(d)
    rng = np.random.default_rng(3)
    n = 400
    lon0, lat0, trk = rng.uniform(-8, 20, n), rng.uniform(38, 58, n), rng.uniform(0, 360, n)
    pts = []
    for k in range(10):
        t = NOW - 1200 * (9 - k)
        for i in range(n):
            km = 0.23 * 1200 * (k - 5)
            lat = lat0[i] + km * np.cos(np.radians(trk[i])) / 111.2
            lon = lon0[i] + km * np.sin(np.radians(trk[i])) / 111.2 / np.cos(np.radians(lat0[i]))
            if abs(lat) < 80:
                pts.append((t, dict(icao=f"{i + 1:x}", call=f"DLH{i}", lat=float(lat), lon=float(lon), trk=float(trk[i]))))
    fl = fp.trace(snaps(*pts), ground)
    s = fp.slices(fl, fp.REGIONS[EUROPE], 24, ground)
    h = fp.History(d / "none")
    h.snaps = {NOW: fl.table[:1]}
    lines = [fp.status_message(0, h, None, False, NOW + 60), "N\t" + ",".join("7" * 12)]
    for x in reversed(s):
        lines += fp.slice_messages(0, x)
    lines.append(fp.list_message(0, s))
    (d / "data.txt").write_text("\n====\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    def play(script, view=0):
        raw = d / "shot.raw"
        r = subprocess.run([str(exe), str(view), str(d / "data.txt")], input=script.replace("SHOT", raw.as_posix()) + "\n",
                           capture_output=True, text=True, timeout=120)
        assert r.returncode == 0, r.stderr[-500:]
        pic = np.fromfile(raw, np.uint16).reshape(480, 480) if "SHOT" in script else None
        return r.stdout.strip().splitlines(), pic
    play.fl, play.sl, play.dir = fl, s, d
    return play


def light(pic):
    """Sum of the picture's brightness over the map, without the words at the top."""
    p = pic[90:410].astype(int)
    return int(((p >> 11) * 2 + (p >> 5 & 63) + (p & 31) * 2).sum())


def test_waits_without_data(sim):
    out, pic = sim("run 3000\nstate\nsnap SHOT")
    assert out[0].startswith("WAIT") and "n0" in out[0]
    assert len(np.unique(pic[90:410])) > 4       # the map is there


def test_runs_in_then_now_then_replay_and_round_again(sim):
    out, _ = sim("data\nrun 3000\nstate\nrun 6000\nstate\nrun 18000\nstate\nrun 40000\nstate\nrun 50000\nstate")
    assert [x.split()[0] for x in out] == ["INTRO", "NOW", "LOOP", "NOW", "LOOP"] or \
        [x.split()[0] for x in out][:3] == ["INTRO", "NOW", "LOOP"]
    assert f"n{len(sim.sl)}" in out[1]


def test_trails_build_up(sim):
    _, dark = sim("run 3000\nsnap SHOT")
    _, lit = sim("data\nrun 9000\nsnap SHOT")
    assert light(lit) > 1.3 * light(dark)


@pytest.mark.parametrize("script", ["run 9000", "run 31000", "run 9000\nhold 240 200\nrun 300\ntap 450 20\nrun 500",
                                    "run 9000\ntap 240 200\nrun 700", "run 9000\nswipe 200 100 200 350\nrun 700",
                                    "run 9000\ndrag 460 440 200 1500"])
def test_partial_painting_leaves_nothing_behind(sim, script):
    # only the pieces that change are painted; painting everything at the same moment must give the same picture,
    # but for the daylight, which each row catches up with once in 32 frames
    _, part = sim(f"data\n{script}\nframe\nsnap SHOT")
    _, full = sim(f"data\n{script}\nrepaint\nsnap SHOT")
    for shift, mask in ((11, 31), (5, 63), (0, 31)):
        assert abs((part >> shift & mask).astype(int) - (full >> shift & mask)).max() <= 2


def test_a_jump_in_time_shows_at_once(sim):
    # one frame after the first word from the PC no row may lag behind with its daylight
    (sim.dir / "clock.txt").write_text(f"I\t0\t0\t3600\tPARIS\t{NOW // 86400 * 86400 + 25200}\tLOADING\n", encoding="utf-8", newline="\n")
    script = f"run 1000\nmsg {(sim.dir / 'clock.txt').as_posix()}\nrun 33"
    _, one = sim(f"{script}\nsnap SHOT")
    _, full = sim(f"{script}\nrepaint\nsnap SHOT")
    assert abs((one >> 5 & 63).astype(int) - (full >> 5 & 63))[100:410].max() <= 2


@pytest.mark.parametrize("script", ["drag 460 440 200 1500", "drag 460 440 200 1500\nrun 300", "run 20000", "swipe 200 100 200 350\nrun 2500"])
def test_rows_do_not_come_apart(sim, script):
    # rows are painted in two turns and faded in four; if those drift apart, rows two or four apart look more alike
    # than closer ones
    _, pic = sim(f"data\nrun 9000\n{script}\nsnap SHOT")
    g = (pic[100:410] >> 5 & 63).astype(int)
    apart = [abs(g[k:] - g[:-k]).mean() for k in (1, 2, 4)]
    assert apart[1] > 1.1 * apart[0] and apart[2] > 1.05 * apart[1]


def test_points_are_where_the_pc_says(sim):
    # right after the run-in the planes stand at their gliding positions
    _, pic = sim("data\nrun 8000\nsnap SHOT")
    s = sim.sl[-1]
    w = np.frombuffer(s.data, "<u4").reshape(-1, 3)
    L, i, t = sim.fl.legs, s.leg, np.full(len(s.leg), NOW + 68.0)
    x, y, _ = fp.REGIONS[EUROPE].project(L.at(i, t))
    ok = (x > 5) & (x < 475) & (y > 100) & (y < 400)
    hit = []
    for a, b in zip(x[ok], y[ok]):
        box = pic[int(b) - 1:int(b) + 2, int(a) - 1:int(a) + 2].astype(int)
        hit.append(((box >> 5 & 63) + (box >> 11) * 2).max() > 75)
    assert len(w) == len(i) and np.mean(hit) > 0.95


def test_tap_reports_a_plane_and_shows_its_card(sim):
    out, _ = sim("data\nrun 9000\ntap 240 200\nstate")
    tap = fp.Report.read(out[0].split("report ")[1]).tap
    card = fp.card_message(sim.fl, sim.sl, *tap)
    (sim.dir / "card.txt").write_text(card + "\n", encoding="utf-8", newline="\n")
    _, a = sim("data\nrun 9000\ntap 240 200\nrun 200\nsnap SHOT")
    out, b = sim(f"data\nrun 9000\ntap 240 200\nmsg {(sim.dir / 'card.txt').as_posix()}\nrun 200\nsnap SHOT\nrun 31000\nstate")
    assert (a[345:405, 10:150] != b[345:405, 10:150]).mean() > 0.3
    assert " k" not in out[0]                    # gone after half a minute


def test_swipes_and_holds(sim):
    out, _ = sim("data\nrun 9000\nswipe 400 200 100 200\nstate\nswipe 100 200 400 200\nswipe 100 200 400 200\nstate")
    assert " v1 " in out[0] and "0 slices" in out[0] and " v11 " in out[1]
    out, _ = sim("data\nrun 9000\nhold 240 200\ntap 350 70\nstate")                    # North America on the page
    assert " v1 " in out[0]
    out, _ = sim("data\nrun 9000\nhold 240 200\ntap 30 400\ntap 450 20\nrun 30000\nstate")   # replay off: stays at now
    assert out[0].startswith("NOW") and " l0 " in out[0]
    out, _ = sim("data\nrun 9000\nswipe 200 100 200 350\nrun 1500\nstate\nswipe 200 350 200 100\nrun 200\nstate")
    assert out[0].startswith("LOOP") and out[1].startswith("INTRO")


def test_dragging_the_graph_goes_to_that_time(sim):
    out, _ = sim("data\nrun 9000\ndrag 460 440 240 1500\nstate\nrun 1000\nstate")
    ago = [float(x.split("(")[1].split()[0]) for x in out]
    assert out[0].startswith("LOOP") and 80 < ago[0] < 110 and ago[1] < ago[0]


def test_bad_lines_do_no_harm(sim):
    bad = sim.dir / "bad.txt"
    bad.write_text("\n".join(["S", "S\t0\t5", "S\t0\t5\t1\t0\t99999999\t0\t0\t0\t\t0\t0000", "S\t0\t6\t1\t10\t5\t0\t0\t0\t\t600\t0000",
                              "S\t0\t7\t1\t10\t-4\t0\t0\t9\t\t0\t", "L\t0\t", "I\t0\tx\ty\tz\t", "T\ta\tb\tc\td:e", "N\tx,y", "", "\t\t\t"]) + "\n",
                   encoding="utf-8", newline="\n")
    out, _ = sim(f"msg {bad.as_posix()}\nrun 2000\nstate\ndata\nrun 9000\nstate")
    assert out[1].startswith("NOW")


def test_old_data_runs_out_quietly(sim):
    # the PC stops answering: planes glide to the end of what was sent, then the screen says so
    out, pic = sim("data\nloop 0\nrun 9000\nstep 500\nrun 2880000\nstate\nsnap SHOT")
    assert out[0].startswith("NOW") and " v0 " in out[0]
    red = pic[456:478, 250:470]
    assert ((red >> 11) > 20).sum() > 50
