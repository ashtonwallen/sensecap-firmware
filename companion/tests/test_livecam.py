from sensecap import livecam


def test_cams_fit_the_screen():
    groups = []
    for c in livecam.CAMS:
        if not groups or groups[-1] != c.group:
            assert c.group not in groups, f"{c.group} is split"
            groups.append(c.group)
        assert len(c.name) <= 22, c.name          # picker button: 268 px at 12 px a character
        assert c.name == c.name.upper() and "|" not in c.name and "\t" not in c.name
    for g in groups:
        assert len(g) <= 12, g                      # picker group button: 148 px
    assert len(livecam.CAMS) <= 255                 # MAX_CAMS in livecam.h (and a byte in its memory)
    assert len({c.video for c in livecam.CAMS}) == len(livecam.CAMS)


def test_list_and_frame_messages():
    msg = livecam.list_message()
    assert msg.startswith("l\t") and msg.count("|") == len(livecam.CAMS)
    head, body = livecam.frame_messages(7, b"\xff\xd8" + bytes(30000), cam=5)[1].split("\n", 1)
    assert head.split("\t") == ["f", "7", str(livecam.CHUNK // 4 * 3), "30002", "5"]


def test_stream_address_expiry():
    hls = "https://manifest.googlevideo.com/api/manifest/hls_playlist/expire/1796000000/ei/x/ip/1/index.m3u8"
    assert livecam.expires(hls) == 1796000000
    assert livecam.expires("https://rr1.googlevideo.com/videoplayback?expire=1796000123&ei=x") == 1796000123
    assert livecam.expires("https://example.com/live.m3u8") > livecam.time.time() + 3600


def test_every_camera_has_a_place_and_dark_follows_the_sun():
    for c in livecam.CAMS:
        assert c.group in livecam.GROUP_PLACE, c.group
    assert set(livecam.CAM_PLACE) <= {c.name for c in livecam.CAMS}
    # 2026-06-21: Portland ME at 16:00 UTC (noon EDT) is day; at 06:00 UTC (2 am) is night
    noon, night = 1782057600, 1782021600
    assert livecam.sun_altitude(43.66, -70.25, noon) > 60
    assert livecam.sun_altitude(43.66, -70.25, night) < -10
    msg = livecam.dark_message(night)
    assert msg.startswith("n\t") and len(msg) == 2 + len(livecam.CAMS)
    names = [c.name for c in livecam.CAMS]
    i, j = names.index("PORTLAND HEAD LIGHT"), names.index("PUPPY PLAYROOM")
    assert msg[2 + i] == "1" and msg[2 + j] == "0" and livecam.dark_message(noon)[2 + i] == "0"


def test_night_ok_names_exist():
    assert livecam.NIGHT_OK <= {c.name for c in livecam.CAMS}
