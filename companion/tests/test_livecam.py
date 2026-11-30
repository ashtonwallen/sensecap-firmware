from sensecap import livecam


def test_cams_fit_the_screen():
    groups = []
    for c in livecam.CAMS:
        if not groups or groups[-1] != c.group:
            assert c.group not in groups, f"{c.group} is split"
            groups.append(c.group)
        assert len(c.name) <= 22, c.name          # picker button: 268 px at 12 px a character
        assert c.name == c.name.upper() and "|" not in c.name and "\t" not in c.name
        assert len(f"{c.name}  {c.credit}") <= 38, c.name
    assert len(groups) <= 8                         # picker rows
    for g in groups:
        assert 1 <= sum(c.group == g for c in livecam.CAMS) <= 8, g
    assert len(livecam.CAMS) <= 64                  # MAX_CAMS in livecam.h
    assert len({c.video for c in livecam.CAMS}) == len(livecam.CAMS)


def test_list_and_frame_messages():
    msg = livecam.list_message()
    assert msg.startswith("l\t") and msg.count("|") == len(livecam.CAMS)
    head, body = livecam.frame_messages(7, b"\xff\xd8" + bytes(30000), cam=5)[1].split("\n", 1)
    assert head.split("\t") == ["f", "7", str(livecam.CHUNK // 4 * 3), "30002", "5"]
