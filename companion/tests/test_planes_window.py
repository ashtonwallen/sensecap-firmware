"""Window alerts: 'plane in view' events from SDR Multitool's plane service, passed to the screen as win lines."""
from sensecap import planes


def ev(i, ts, eta, icao="a1b2c3", kind="in_view", phase="landing", cs="AAL2330"):
    return {"id": i, "ts": ts, "kind": kind, "data": {"icao": icao, "callsign": cs, "eta_s": eta, "phase": phase}}


def test_new_alert_counts_down():
    w = planes.WindowWatch()
    w.take([ev(5, 1000.0, 45)], now=1000.0)
    assert w.after == 5
    assert w.lines(now=1010.0) == ["win\tA1B2C3\t35\tLANDING\tAAL2330"]


def test_old_events_and_other_kinds_are_left_out():
    w = planes.WindowWatch()
    w.take([ev(1, 100.0, 0), ev(2, 1000.0, 0, kind="interesting", icao="ffffff")], now=1000.0)
    assert w.lines(now=1000.0) == []
    assert w.after == 2


def test_alert_runs_out_after_it_was_due():
    w = planes.WindowWatch()
    w.take([ev(1, 1000.0, 10)], now=1000.0)
    assert w.lines(now=1000.0 + 10 + planes.WIN_KEEP)
    w.take([], now=1000.0 + 11 + planes.WIN_KEEP)
    assert w.lines(now=1000.0 + 11 + planes.WIN_KEEP) == []


def test_soonest_first_and_name_falls_back():
    w = planes.WindowWatch()
    w.take([ev(1, 1000.0, 40, icao="aaaaaa"), ev(2, 1000.0, 5, icao="bbbbbb", cs=None, phase="on the runway")],
           now=1000.0)
    lines = w.lines(now=1000.0)
    assert lines[0] == "win\tBBBBBB\t5\tON THE RUNWAY\tBBBBBB"
    assert lines[1].startswith("win\tAAAAAA\t40\t")
