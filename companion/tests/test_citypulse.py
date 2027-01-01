"""City Pulse without a network: reading both kinds of feed, joining positions into paths, the chunks the screen gets, and
the firmware's touch paths in the PC harness (skipped where clang++ is missing)."""
import asyncio
import json
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).parents[1] / "tools"))
from sensecap import citypulse as cp

T0 = int(time.time()) // 900 * 900 - 7200      # a quarter of an hour's start; recent, as the history drops old chunks
HEL = cp.CITIES["helsinki"]


# ---- helpers --------------------------------------------------------------------------------------------------
def varint(n):
    out = b""
    while True:
        n, d = n >> 7, n & 127
        out += bytes([d | (128 if n else 0)])
        if not n:
            return out


def num(k, v):
    return varint(k << 3) + varint(v)


def blob(k, b):
    return varint(k << 3 | 2) + varint(len(b)) + b


def flt(k, v):
    return varint(k << 3 | 5) + struct.pack("<f", v)


def feed(cars, stamp=T0):
    b = blob(1, blob(1, b"2.0") + num(3, stamp))
    for vid, route, lat, lon, t in cars:
        pos = flt(1, lat) + flt(2, lon) + flt(3, 90.0)
        b += blob(2, blob(1, b"e") + blob(4, blob(1, blob(5, route.encode())) + blob(2, pos) + (num(5, t) if t else b"") + blob(8, blob(1, vid.encode()))))
    return b


def drive(rec, vehicle="1/2", kind=cp.BUS, start=T0, seconds=900, every=5, speed=10.0, lat=60.2, lon=24.9, **kw):
    """A vehicle going east, and the recorder listening all the while."""
    rec.spans = rec.spans or [[start, start]]
    rec.heard = rec.spans[-1][1] = start + seconds
    for s in range(0, seconds + 1, every):
        rec.add(vehicle, kind, start + s, lat, lon + s * speed / (111320 * np.cos(np.radians(HEL.lat))), **kw)


def decode(p):
    """What the firmware makes of a chunk: for each path its kind and points (seconds, pixels)."""
    out, o = [], 0
    end = len(p.data) - 7 * p.flashes
    while o < end:
        x, y, t, kind, n = struct.unpack_from("<hhHBB", p.data, o)
        o += 8
        pts = [(t * p.unit / 1000, x / 8, y / 8)]
        for _ in range(n):
            dt, dx, dy = struct.unpack_from("<Bbb", p.data, o)
            o += 3
            t, x, y = t + dt, x + dx, y + dy
            pts.append((t * p.unit / 1000, x / 8, y / 8))
        out.append((kind, np.array(pts)))
    assert o == end and len(out) == p.paths
    return out


def unpack6(s):
    v = np.frombuffer(s.encode(), "u1").astype(int) - 48
    v = v.reshape(-1, 4)
    w = v[:, 0] << 18 | v[:, 1] << 12 | v[:, 2] << 6 | v[:, 3]
    return np.stack([w >> 16 & 255, w >> 8 & 255, w & 255], 1).astype("u1").tobytes()


# ---- feeds ----------------------------------------------------------------------------------------------------
def test_gtfs_positions():
    made, f = cp.positions(feed([("7", "501", 43.7, -79.4, T0 - 5), ("8", "", 43.8, -79.3, 0), ("9", "1", 0.0, 0.0, T0)]))
    assert [(x.vehicle, x.route, x.t) for x in f] == [("7", "501", T0 - 5), ("8", "", T0)]     # no time: the feed's own
    assert made == T0 and f[0].lat == pytest.approx(43.7, abs=1e-5) and f[0].bearing == 90


@pytest.mark.parametrize("bad", [b"<html>busy</html>", feed([("7", "1", 1.0, 2.0, T0)])[:-9], b"\xff" * 40])
def test_gtfs_rubbish(bad):
    with pytest.raises(ValueError):
        cp.positions(bad)


def test_empty_feed():
    assert cp.positions(b"") == (0, [])


def test_take_drops_old_and_future():
    rec = cp.Recorder(cp.CITIES["toronto"])
    fixes = [cp.Fix("4401", "501", T0 - 10, 43.7, -79.4), cp.Fix("b", "7", T0 - 5000, 43.7, -79.4), cp.Fix("c", "7", T0 + 500, 43.7, -79.4)]
    assert cp.take(rec, fixes, T0) == 1
    assert list(rec.tracks) == ["4401"] and rec.tracks["4401"].kind == cp.TRAM


def hsl(event="vp", mode="tram", **v):
    body = {"desi": "4", "lat": 60.17, "long": 24.94, "tsi": T0, "hdg": 90, "dl": -130, "spd": 5} | v
    return f"/hfp/v2/journey/ongoing/{event}/{mode}/0040/00412/1004/1/Munkkiniemi/12:00/1/3/60;24/19/73/44", json.dumps({event.upper(): body}).encode()


def test_hsl_message():
    rec = cp.Recorder(HEL)
    cp.hsl_message(rec, *hsl(), T0 + 1)
    k = rec.tracks["40/412"]
    assert (k.kind, k.line, k.dest, k.late) == (cp.TRAM, "4", "Munkkiniemi", 130)
    cp.hsl_message(rec, *hsl("doo"), T0 + 1)
    cp.hsl_message(rec, *hsl("tlr"), T0 + 1)
    assert [e[3] for e in rec.events] == [cp.DOORS, cp.GREEN]


@pytest.mark.parametrize("topic,body", [
    hsl(lat=None, long=None), hsl(tsi=T0 - 9999), ("/hfp/v2", b"{}"), (hsl()[0], b"not json"), (hsl()[0], b"[]"), (hsl()[0], b"{}"),
    (hsl()[0], b'{"VP": 3}'), (hsl()[0], b"\xff\xfe")])
def test_hsl_bad_messages_are_skipped(topic, body):
    rec = cp.Recorder(HEL)
    cp.hsl_message(rec, topic, body, T0)
    assert not rec.tracks and not rec.events


def test_line_names():
    assert [cp.hsl_line(r) for r in ("2533", "1069", "31M1", "1013", "3001I", "1006T", "")] == ["533", "69", "M1", "13", "I", "6T", ""]
    assert cp.mbta_kind("Red", "") == cp.METRO and cp.mbta_kind("Green-B", "") == cp.TRAM and cp.mbta_kind("CR-Lowell", "") == cp.TRAIN
    assert cp.seq_kind("F1-18", "") == cp.FERRY and cp.seq_kind("FGBN-5", "") == cp.TRAIN and cp.seq_kind("180-4", "") == cp.BUS


def test_mqtt_packets():
    assert cp.Mqtt.packet(0x82, b"x" * 321)[:3] == bytes([0x82, 0xC1, 0x02])        # the specification's example length
    assert cp.Mqtt.text("MQTT") == b"\0\4MQTT"


# ---- paths ------------------------------------------------------------------------------------------------------
def test_wild_position_is_ignored():
    rec = cp.Recorder(HEL)
    drive(rec, seconds=60)
    n = len(rec.tracks["1/2"].pts)
    rec.add("1/2", cp.BUS, T0 + 63, 60.3, 24.9)          # 11 km in three seconds
    assert len(rec.tracks["1/2"].pts) == n


def test_silence_breaks_the_path():
    rec = cp.Recorder(HEL)
    drive(rec, seconds=60)
    drive(rec, start=T0 + 600, seconds=60, lat=60.25)
    assert None in rec.tracks["1/2"].pts


def test_stop_is_held_then_left():
    """Standing for two minutes, then a position 60 m on: the vehicle waits, it does not creep."""
    rec = cp.Recorder(HEL)
    drive(rec, seconds=60)
    at = rec.tracks["1/2"].pts[-1]
    rec.add("1/2", cp.BUS, T0 + 180, 60.2, 24.9 + (600 + 60) / 55300)
    hold = rec.tracks["1/2"].pts[-2]
    assert hold[1:] == at[1:] and T0 + 165 <= hold[0] <= T0 + 176


def test_bend_keeps_ends_and_needs_directions():
    a, b = (0.0, 0.0, 0.0), (30.0, 200.0, 200.0)
    mid = cp.bend(a, b, 90, 0, 30)                         # east, then north: round the corner below the straight line
    assert mid and all(p[1] > p[2] for p in mid)
    assert cp.bend(a, b, None, 0, 30) == [] and cp.bend(a, b, 270, 0, 30) == []


def test_cut_is_continuous():
    rec = cp.Recorder(HEL)
    drive(rec, seconds=1800)
    a, b = rec.cut(T0, T0 + 900), rec.cut(T0 + 900, T0 + 1800)
    assert len(a.n) == len(b.n) == 1
    assert a.t[-1] == 9000 and b.t[0] == 0 and abs(int(a.x[-1]) - int(b.x[0])) <= 1


def test_parked_vehicles_leave():
    rec = cp.Recorder(HEL)
    drive(rec, seconds=100)
    last = rec.tracks["1/2"].pts[-1]
    for s in range(110, 1500, 10):
        rec.add("1/2", cp.BUS, T0 + s, 60.2, last[1] / 55320 + HEL.lon)
    c = rec.cut(T0, T0 + 900)
    assert c.t.max() < 2500                                # a minute after it stopped, not at the end


def test_thin_keeps_corners():
    line = np.array([(t, t * 10.0, 0.0) for t in range(50)] + [(50 + t, 500.0, t * 10.0) for t in range(50)])
    keep = np.flatnonzero(cp.thin(line, 8, 120))
    assert keep[0] == 0 and keep[-1] == 99 and len(keep) <= 5 and any(48 <= i <= 51 for i in keep)


# ---- chunks -----------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("vi", [0, 1])
def test_encode_places_match(vi):
    v = cp.VIEWS[vi]
    rec = cp.Recorder(HEL)
    drive(rec, seconds=900, lat=v.lat, lon=v.lon - 0.05, kind=cp.TRAM)
    c = rec.cut(T0, T0 + 900)
    p = cp.encode(c, v)
    assert p.paths >= 1
    for kind, pts in decode(p):
        assert kind == cp.TRAM
        cx, cy, s = cp.window(v)
        for t, x, y in pts[:: max(1, len(pts) // 5)]:
            east = cp.metres(HEL, v.lat, v.lon - 0.05)[0] + 10 * t
            assert x == pytest.approx((east - cx) * s + 240, abs=6) and y == pytest.approx(240, abs=1)


def test_encode_splits_long_steps():
    c = cp.Chunk.make(T0, T0 + 900, [("v", cp.TRAIN, "I", "", np.array([(T0, -9000.0, 0.0), (T0 + 900, 9000.0, 0.0)]))])
    (kind, pts), = decode(cp.encode(c, cp.VIEWS[0]))
    assert kind == cp.TRAIN and len(pts) > 5 and pts[-1][0] == pytest.approx(900, abs=4)


def test_encode_nothing():
    p = cp.encode(cp.Chunk.make(T0, T0 + 900, []), cp.VIEWS[0])
    assert (p.paths, p.data, p.count) == (0, b"", 0)
    assert len(cp.piece_messages(0, p)) == 1               # the screen still learns that the quarter of an hour was empty


def test_messages_fit_and_join():
    rec = cp.Recorder(HEL)
    for i in range(400):
        drive(rec, vehicle=f"1/{i}", every=30, lat=60.12 + i * 0.0004, speed=5 + i % 7)
    p = cp.encode(rec.cut(T0, T0 + 900), cp.VIEWS[0])
    msgs = cp.piece_messages(0, p)
    assert len(msgs) > 1 and max(map(len, msgs)) < 32_000
    assert b"".join(unpack6(m.split("\t")[11]) for m in msgs)[:len(p.data)] == p.data


def test_flashes():
    rec = cp.Recorder(HEL)
    drive(rec, seconds=60)
    p = cp.encode(rec.cut(T0, T0 + 5), cp.VIEWS[0], 50, True, [(T0 + 2, 0.0, 0.0, cp.GREEN), (T0 + 2, 9e5, 0.0, cp.DOORS), (T0 + 99, 0.0, 0.0, 0)])
    assert p.flashes == 1 and struct.unpack("<HhhB", p.data[-7:])[0] == 40 and p.data[-1] == cp.GREEN


def test_history_round_trip(tmp_path):
    rec = cp.Recorder(HEL)
    drive(rec, seconds=1900, line="13", dest="Kamppi")
    h = cp.History(HEL, tmp_path, tmp_path / "none")
    now = T0 + 1900
    cp.close(rec, h, now)
    assert sorted(h.chunks) == [T0, T0 + 900]
    (tmp_path / "helsinki" / "123.npz").write_bytes(b"broken")
    again = cp.History(HEL, tmp_path, tmp_path / "none")
    a, b = h.chunks[T0], again.chunks[T0]
    assert (a.x == b.x).all() and b.who[0][1:] == ["13", "Kamppi"] and 123 not in again.chunks


def test_silence_is_left_out(tmp_path):
    """The PC slept from the 5th to the 12th minute: two chunks with a hole, not one with an empty city in it."""
    rec = cp.Recorder(HEL)
    h = cp.History(HEL, tmp_path, tmp_path / "none")
    for s in [*range(0, 300, 5), *range(720, 1000, 5)]:
        rec.hear(T0 + s + 6)
        rec.add("1/2", cp.BUS, T0 + s, 60.2, 24.7 + s * 1e-4)
    cp.close(rec, h, T0 + 1000)
    assert [(c.t0 - T0, c.dur) for c in h.chunks.values()] == [(0, 401), (720, 180)]


def test_unfinished_quarter_is_on_disk(tmp_path):
    rec = cp.Recorder(HEL)
    drive(rec, seconds=500)
    h = cp.History(HEL, tmp_path, tmp_path / "none")
    cp.close(rec, h, T0 + 500)
    assert not h.chunks
    c, = cp.History(HEL, tmp_path, tmp_path / "none").chunks.values()
    assert c.t0 == T0 and c.dur == 500 - HEL.lag - 30
    drive(rec, start=T0 + 500, seconds=600, lon=24.9 + 5000 / 55300)
    cp.close(rec, h, T0 + 1000)
    assert [p.name for p in (tmp_path / "helsinki").iterdir()] == [f"{T0}.npz"] and h.chunks[T0].dur == 900


def test_city_asleep(tmp_path):
    """No vehicle at all, but the feed answers: the live picture goes on, empty."""
    rec = cp.Recorder(HEL)
    play = player(rec, tmp_path)
    rep = cp.Report(boot="1")
    play.start(rep)
    sent = []
    for s in range(0, 400, 5):
        rec.hear(T0 + s)
        sent += play.live(rep, T0 + s)
    assert sent and sent[-1].paths == 0 and sent[-1].end >= T0 + 395 - HEL.lag - HEL.step


def test_history_keeps_a_day(tmp_path):
    h = cp.History(HEL, tmp_path, tmp_path / "none")
    for i in range(100):
        h.chunks[T0 + i * 900] = cp.Chunk.make(T0 + i * 900, T0 + i * 900 + 900, [])
    h.prune(T0 + 90_000)
    assert len(h.chunks) == 96 and min(h.chunks) == T0 + 4 * 900
    assert len(h.last(3)) == 12


def test_report():
    r = cp.Report.read(f"v1 l2 m4700 b12 n97 k{T0}:900:12:431")
    assert (r.view, r.loop, r.room, r.held, r.tap) == (1, 2, 4700, 97, (T0, 900, 12, 431))
    for bad in ("v99 l0", "vx", "v0 l7", "k1:2"):
        assert cp.Report.read(bad) is None


def player(rec, tmp_path):
    recs = {k: cp.Recorder(c) for k, c in cp.CITIES.items()} | {rec.city.key: rec}
    return cp.Player(recs, {k: cp.History(c, tmp_path, tmp_path / "none") for k, c in cp.CITIES.items()})


def test_live_chunks_join(tmp_path):
    rec = cp.Recorder(HEL)
    drive(rec, seconds=600, every=2)
    play = player(rec, tmp_path)
    rep = cp.Report(boot="1")
    play.start(rep)
    first = play.live(rep, T0 + 60 + HEL.lag)
    assert [(p.t0, p.dur, p.live) for p in first] == [(T0, 60, True)]
    for p in first:
        play.gave(0, p)
    spots = [decode(first[0])[0][1][-1][1]]
    for s in range(61, 185):
        for p in play.live(rep, T0 + s + HEL.lag):
            play.gave(0, p)
            if p.dur == HEL.step:
                pts = decode(p)[0][1]
                assert pts[0][1] == pytest.approx(spots[-1], abs=0.3)      # goes on where the last one stopped
                spots.append(pts[-1][1])
    assert (T0, 180) in play.held and len(play.held) == 1                   # three minutes in one piece


def test_live_chunks_do_not_pile_up(tmp_path):
    """Forty minutes as the main loop plays them: what the screen holds never overlaps for long and has no holes."""
    rec = cp.Recorder(HEL)
    play = player(rec, tmp_path)
    rep = cp.Report(boot="1")
    play.start(rep)
    most = 0
    for s in range(0, 2400, 5):
        now = T0 + s + HEL.lag
        rec.hear(now)
        rec.add("1/2", cp.BUS, T0 + s, 60.2, 24.7 + s * 1e-4)
        cp.close(rec, play.hists["helsinki"], now)
        for p in play.live(rep, now):
            play.gave(0, p)
        for p in play.finished(rep)[0]:
            if p.key not in play.held:
                play.gave(0, p)
        most = max(most, len(play.held))
    held = sorted(play.held.values(), key=lambda p: p.t0)
    assert most <= 2 + 1 + 120 // HEL.step + 1
    assert [p.live for p in held[:2]] == [False, False] and all(p.live for p in held[2:])
    assert all(a.end == b.t0 for a, b in zip(held, held[1:])) and 0 <= held[0].t0 - T0 < 10


class FakeScreen:
    service, connects = True, 1

    def __init__(self):
        self.got = []

    async def send(self, text):
        self.got.append(text)
        return True


def test_serve(tmp_path):
    """The main loop with a screen that has just started, a tap on a vehicle, then a swipe to a city without any data."""
    now = time.time()
    rec = cp.Recorder(HEL)
    drive(rec, start=now - 1500, seconds=1490, lat=60.222, lon=24.75, line="550")
    rec.heard = now
    play, screen, rep = player(rec, tmp_path), FakeScreen(), cp.Report(boot="1")

    async def go():
        nonlocal rep
        changed, wanted = asyncio.Event(), asyncio.Event()
        task = asyncio.create_task(cp.serve(screen, play, lambda: rep, changed, wanted, []))
        await asyncio.sleep(0.7)
        assert wanted.is_set()                             # Helsinki on the screen: listen to the message stream
        p = next(iter(play.held.values()))
        rep = cp.Report(boot="1", tap=(p.t0, p.dur, 0, p.dur // 2))
        changed.set()
        await asyncio.sleep(0.3)
        rep = cp.Report(view=3, boot="1")
        changed.set()
        await asyncio.sleep(0.3)
        assert not wanted.is_set() and not task.done()
        task.cancel()
    asyncio.run(go())
    kinds = [m.split("\t")[:2] for m in screen.got]
    assert kinds[0] == ["I", "0"] and ["L", "0"] in kinds and ["C", "0"] in kinds and ["I", "3"] in kinds
    assert [m for m in screen.got if m.startswith("T\tBUS 550")]
    assert not [k for k in kinds if k == ["C", "3"]]
    sent = [m.split("\t") for m in screen.got if m.startswith("C")]
    assert sent[0][5] == "1" and {m[5] for m in sent} == {"0", "1"}       # the live end first, then what is finished


def test_card(tmp_path):
    rec = cp.Recorder(HEL)
    drive(rec, seconds=300, lat=60.222, lon=24.9, line="550", dest="Itäkeskus(M)", late=185)
    p = cp.encode(rec.cut(T0, T0 + 300), cp.VIEWS[0], 4000, True)
    t = cp.card(p, (T0, 300, 0, 150), rec, T0 + 301).split("\t")
    assert t[1] == "BUS 550" and t[3][:6] in ("22 MPH", "23 MPH") and t[3].endswith("3 MIN LATE")
    assert t[2].startswith("IT") and t[2].isascii()
    assert cp.card(p, (T0, 300, 99, 0), rec, T0) is None


def test_status():
    rec = cp.Recorder(HEL)
    last = lambda fetching=True: cp.status_message(0, rec, T0, fetching).split("\t")[5]
    assert last() == "LOADING" and last(False) == "NO ANSWER FROM HELSINKI"
    rec.heard = T0 - 20
    assert last() == ""
    rec.heard = T0 - 600
    assert last() == "NO DATA FOR 10 MIN"
    assert cp.status_message(0, rec, T0, True).split("\t")[4] == "7200"


# ---- the firmware -------------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def sim(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("needs clang++")
    import citypulse_preview as pv
    work = tmp_path_factory.mktemp("sim")
    exe = pv.build(work)
    rec = cp.Recorder(HEL)
    for i in range(60):
        drive(rec, vehicle=f"1/{i}", seconds=3600, every=20, lat=60.14 + i * 0.002, lon=24.75, speed=4 + i % 9, kind=i % 5)
    chunks = [rec.cut(T0 + i * 900, T0 + i * 900 + 900) for i in range(4)]
    rec.heard = T0 + 3000
    lines = []
    for v in range(len(cp.VIEWS)):
        lines.append(cp.status_message(v, rec, T0 + 3000, True))
        for c in chunks if v < 2 else []:
            lines += cp.piece_messages(v, cp.encode(c, cp.VIEWS[v]))
    (work / "m.txt").write_text("\n====\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    def play(script, view=0, messages=None):
        r = subprocess.run([str(exe), str(view), str(messages or work / "m.txt")], input=script, capture_output=True, text=True, timeout=120)
        assert r.returncode == 0, r.stderr
        return r.stdout.strip().splitlines()
    play.dir = work
    return play


def test_firmware_phases(sim):
    a = sim("state\ndata\nrun 1000\nstate\nrun 9000\nstate\nrun 21000\nstate\n")
    assert [x.split(" at ")[0] for x in a] == ["HELSINKI WAIT", "HELSINKI INTRO", "HELSINKI NOW", "HELSINKI LOOP"]
    assert "(19 s ago)" in a[2] and "n4" in a[2]


def test_firmware_touch(sim):
    a = sim("data\nrun 10000\ntapcar\nstate\nswipe 400 200 100 200\nstate\nswipe 100 200 400 200\nstate\n")
    assert " k" in a[0] and a[1].startswith("HELSINKI CENTRE WAIT") and a[2].startswith("HELSINKI WAIT")
    a = sim("data\nrun 10000\nswipe 240 100 240 350\nrun 1500\nstate\nswipe 240 350 240 100\nstate\ndrag 300 450 60 800\nstate\n")
    assert " LOOP" in a[0] and " INTRO" in a[1] and " LOOP" in a[2]


def test_firmware_menu(sim):
    a = sim("data\nrun 10000\nhold 240 200\ntap 30 305\nstate\ntap 30 80\nstate\n")     # replay off, then the first city again
    assert "l0" in a[0] and a[1].startswith("HELSINKI ")
    a = sim("data\nrun 10000\nhold 240 200\ntap 300 80\nstate\n")
    assert a[0].startswith("HELSINKI CENTRE")


def test_firmware_replaces_chunks_like_the_pc(sim, tmp_path):
    rec = cp.Recorder(HEL)
    play = player(rec, tmp_path)
    rep = cp.Report(boot="1")
    play.start(rep)
    lines = []
    for s in range(0, 2400, 5):
        now = T0 + s + HEL.lag
        rec.hear(now)
        rec.add("1/2", cp.BUS, T0 + s, 60.2, 24.7 + s * 1e-4)
        cp.close(rec, play.hists["helsinki"], now)
        new = play.live(rep, now)
        new += [p for p in play.finished(rep)[0] if p.key not in play.held]
        for p in new:
            play.gave(0, p)
            lines += cp.piece_messages(0, p)
    f = tmp_path / "long.txt"
    f.write_text("\n====\n".join(lines) + "\n", newline="\n")
    assert f" n{len(play.held)}" in sim("data\nstate\n", messages=f)[0]


def test_firmware_survives_bad_messages(sim):
    bad = sim.dir / "bad.txt"
    bad.write_text("\n====\n".join(["C\t0\t5\t900", "C\t0\t5\t900\t0\t0\t1\t1\t0\t9\t0\tabcd", "C\t0\t5\t900\t4000\t0\t1\t50\t0\t12\t0\t" + "o" * 16,
                                    "C\t0\t5\t900\t4000\t0\t1\t1\t9\t12\t0\t" + "0" * 16, "I\t0", "N\t", "N\t1", "T\ta", "L\t0", "", "\t\t\t"]) + "\n", newline="\n")
    assert sim("data\nrun 5000\nstate\n", messages=bad)


def test_firmware_without_pc(sim):
    assert sim("run 5000\nstate\n")[0].startswith("HELSINKI WAIT")
