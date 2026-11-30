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
