"""Tower: callsign marking and tuning choice (needs SDR Multitool's folder for its callsign tables)."""
import pytest

tower = pytest.importorskip("sensecap.tower")


@pytest.fixture(scope="module")
def voice():
    try:
        return tower.sdrmt().voice
    except ImportError:
        pytest.skip("SDR Multitool not found")


@pytest.mark.parametrize("text, want", [
    ("JetBlue one two three four cleared to land", "{JetBlue one two three four} cleared to land"),
    ("Delta 1234 contact departure", "{Delta 1234} contact departure"),
    ("Air Canada 7 5 2 hold short", "{Air Canada 7 5 2} hold short"),
    ("November three four (alpha?) bravo taxi", "{November three four (alpha?) bravo} taxi"),
    ("runway two niner cleared to land", "runway two niner cleared to land"),
    ("information delta wind calm", "information delta wind calm"),
])
def test_mark_callsigns(voice, text, want):
    assert tower.mark_callsigns(text, voice, None) == want


def test_mark_matched_without_airline_name(voice):
    assert tower.mark_callsigns("one two three cleared to land", voice, "JBU123") == "{one two three} cleared to land"


def test_pick_center_keeps_the_channel_off_the_spike():
    for f in tower.FREQS:
        c = tower.pick_center(f["hz"])
        assert tower.DC_GAP <= abs(c - f["hz"]) <= tower.SAMPLE_RATE * 0.44
        assert all(abs(g["hz"] - c) >= 40_000 for g in tower.FREQS)
