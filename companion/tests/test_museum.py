"""Museum: the change interval the screen reports, and when the painting on screen is due (no network)."""
import time

import pytest

mu = pytest.importorskip("sensecap.museum")


def test_parse_interval():
    assert mu.parse_interval(["c6", "0:1a2b3c4d", "i1800"]) == 1800
    assert mu.parse_interval(["c6", "n3"]) is None          # firmware from before the setting
    assert mu.parse_interval(["i5"]) == mu.MIN_IV            # clamped
    assert mu.parse_interval(["i99999999"]) == mu.MAX_IV
    assert mu.parse_interval(["ix", "i"]) is None


def test_due_in():
    assert mu.due_in(1200, 0, 5) == pytest.approx(1195)
    assert mu.due_in(1200, 1190, 5) == 5                     # never under 5 s
    assert mu.due_in(30, 0, 40) == pytest.approx(20)         # the lead is at most a third of the interval
    assert mu.due_in(86400, 3600, 8) == pytest.approx(86400 - 8 - 3600)


@pytest.fixture
def museum(tmp_path, monkeypatch):
    monkeypatch.setattr(mu, "CACHE", tmp_path)
    m = mu.Museum()
    m.state["slots"] = {"0": {"id": "met:1", "at": time.time() - 100}, "1": {"id": "aic:2", "at": time.time() - 100}}
    m.cur, m.cur_since = 0, time.time() - 100
    return m


def test_on_report_changes_interval(museum):
    assert museum.on_screen == mu.ON_SCREEN
    assert not museum._due(0)                                # 100 s of 20 min
    assert museum.on_report(["c6", "i60"]) == [0]            # look again at the painting on screen now
    assert museum.on_screen == 60
    assert museum._due(0)                                    # 100 s of 1 min
    assert not museum._due(1)                                # off screen: a day, as before
    assert museum.on_report(["c6", "i60"]) is None           # no change, nothing to do
    assert museum.on_report(["c6"]) is None


def test_long_interval_holds_off_screen_ones_too(museum):
    museum.on_report(["i86400"])
    assert museum.interval(0, True) > 80000
    museum.state["slots"]["1"]["at"] = time.time() - 25 * 3600
    assert museum._due(1)
    museum.on_report(["i604800"])
    assert not museum._due(1)                                # a week on screen: the others last a week too


def test_relay_passes_report_words(museum, tmp_path, monkeypatch):
    from sensecap import picrelay
    monkeypatch.setattr(picrelay, "CACHE", tmp_path)
    relay = picrelay.Relay(museum)
    relay.next_fetch = [time.time() + 999] * relay.n
    relay.on_report("0 c6 0:e93bf3cf i30")
    assert museum.on_screen == 30
    assert relay.next_fetch[0] <= time.time()               # the painting on screen is looked at again now
    assert relay.have == {0: 0xE93BF3CF}                     # the rest of the report reads as before
