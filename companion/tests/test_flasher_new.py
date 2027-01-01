"""The flasher's NEW and UPDATED marks: what counts as tried. No window, no device."""
from sensecap.flasher import news

FW = {"id": "a", "updated": "2027-01-01 05:00"}


def test_new_until_installed_or_marked():
    assert news(FW, {}, {}) == "NEW"
    assert news(FW, {"b": "2027-01-02 09:00"}, {"b": "2027-01-02 09:00"}) == "NEW"
    assert news(FW, {"a": "2027-01-01 05:10"}, {}) == ""
    assert news(FW, {}, {"a": "2027-01-01 05:10"}) == ""


def test_updated_when_reworked_after_the_last_try():
    assert news(FW, {"a": "2026-12-28 10:00"}, {}) == "UPDATED"
    assert news(FW, {}, {"a": "2026-12-28 10:00"}) == "UPDATED"
    assert news(FW, {"a": "2026-12-28 10:00"}, {"a": "2027-01-01 06:00"}) == ""


def test_no_updated_date():
    assert news({"id": "a"}, {}, {}) == "NEW"
    assert news({"id": "a"}, {"a": "2026-11-28"}, {}) == ""
