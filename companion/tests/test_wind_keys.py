from sensecap.wind import line_key


def test_line_keys():
    # a status change must replace the old status, so both share one key
    assert line_key("info\tNO DATA") == line_key("info\tOPEN-METEO") == "info"
    assert line_key("field\t3\t0\tABC") == "field\t3\t0"
    assert line_key("meta\t3\t1\ta\tb") == "meta\t3\t1"
    assert line_key("slot\t2\t+6 H  7 PM") == "slot\t2"
