from datetime import datetime, timedelta
from zoneinfo import ZoneInfo

from sensecap import snowday as sd

TZ = ZoneInfo(sd.TZ)


def hours(start: datetime, n: int, snow=0.0, rain=0.0, temp=-5.0, sun=0.0, cloud=100.0):
    return [sd.Hour(t=(start + timedelta(hours=i + 1)).timestamp(), snow_cm=snow, rain_mm=rain, temp=temp,
                    sun_el=sun, cloud=cloud) for i in range(n)]


def test_steady_snow_piles_up_and_brings_the_plow():
    start = datetime(2026, 12, 10, 0, 0, tzinfo=TZ)   # overnight: no shovelling
    hs = hours(start, 6, snow=1.5, temp=-6)
    s = sd.replay(hs, hs[-1].t)
    assert 7.5 < s.roof < 9.0                       # 9 cm fell, a little settled
    assert 7.5 < s.car < 9.0
    assert s.walk > 7                               # nobody shovels at night
    assert s.plows, "about 2 inches on the road brings the plow"
    assert s.road < sd.PLOW_AT_CM
    assert s.bank > 3                               # the plow left it on the bank
    assert not s.shovels


def test_plow_comes_round_at_most_hourly():
    start = datetime(2026, 12, 10, 1, 0, tzinfo=TZ)
    s = sd.replay(hours(start, 4, snow=8.0, temp=-8), (start + timedelta(hours=4)).timestamp())
    gaps = [b - a for a, b in zip(s.plows, s.plows[1:])]
    assert all(g >= 3600 for g in gaps)


def test_shovelling_only_in_shop_hours():
    start = datetime(2026, 12, 10, 8, 0, tzinfo=TZ)
    s = sd.replay(hours(start, 3, snow=2.0, temp=-4), (start + timedelta(hours=3)).timestamp())
    assert s.shovels
    assert s.walk < sd.SHOVEL_AT_CM
    local = [datetime.fromtimestamp(t, TZ).hour for t in s.shovels]
    assert all(sd.SHOP_OPEN <= h < sd.SHOP_CLOSE for h in local)


def test_thaw_melts_and_pavement_goes_first():
    start = datetime(2026, 12, 10, 10, 0, tzinfo=TZ)
    hs = hours(start, 3, snow=3.0, temp=-5) + hours(start + timedelta(hours=3), 6, temp=6, sun=20, cloud=10)
    s_end = sd.replay(hs, hs[-1].t)
    s_peak = sd.replay(hs[:3], hs[2].t)
    assert s_end.roof < s_peak.roof - 4
    assert s_end.road == 0 and s_end.walk == 0
    assert s_end.bank > 0                           # banks last longest


def test_no_melt_below_freezing_at_night():
    start = datetime(2026, 12, 10, 0, 0, tzinfo=TZ)
    s = sd.replay(hours(start, 4, temp=-10), (start + timedelta(hours=4)).timestamp(), start_depth_cm=20)
    assert 18 < s.roof <= 20


def test_partial_hour_counts_its_share():
    start = datetime(2026, 12, 10, 1, 0, tzinfo=TZ)
    hs = hours(start, 2, snow=2.0, temp=-6)
    half = sd.replay(hs, hs[0].t + 1800)            # one hour and a half
    assert 2.6 < half.roof < 3.0


def test_rates_follow_current_conditions():
    s = sd.Snow(roof=10, car=10, walk=2, road=2, bank=20)
    up = sd.rates(s, sd.Hour(0, 2.0, 0, -5))
    assert 1.5 < up["roof"] < 2.0
    down = sd.rates(s, sd.Hour(0, 0, 2.0, 5, sun_el=30, cloud=0))
    assert down["roof"] < -1 and down["road"] < -1


def test_storm_total_stops_at_a_dry_spell():
    start = datetime(2026, 12, 10, 0, 0, tzinfo=TZ)
    hs = hours(start, 3, snow=1.0) + hours(start + timedelta(hours=3), 8) + hours(start + timedelta(hours=11), 2, snow=2.0)
    assert sd.storm_total(hs, hs[-1].t) == 4.0


def test_holiday_calendar():
    assert sd.holiday(datetime(2026, 12, 5))
    assert sd.holiday(datetime(2027, 1, 6))
    assert not sd.holiday(datetime(2027, 1, 7))
    assert not sd.holiday(datetime(2026, 11, 26))   # Thanksgiving 2026
    assert sd.holiday(datetime(2026, 11, 27))


def fake_json(now: datetime, snow=1.0, temp=-4.0):
    t0 = now.replace(minute=0, second=0, microsecond=0) - timedelta(hours=71)
    times = [(t0 + timedelta(hours=i)).strftime("%Y-%m-%dT%H:%M") for i in range(90)]
    n = len(times)
    return {
        "current": {"temperature_2m": temp, "apparent_temperature": temp - 5, "relative_humidity_2m": 90,
                    "precipitation": 0.3, "rain": 0, "showers": 0, "snowfall": snow / 4, "snow_depth": 0.12,
                    "weather_code": 73, "cloud_cover": 100, "wind_speed_10m": 6, "wind_direction_10m": 300,
                    "wind_gusts_10m": 11, "visibility": 1500},
        "hourly": {"time": times, "temperature_2m": [temp] * n, "snowfall": [snow] * n, "rain": [0] * n,
                   "showers": [0] * n, "precipitation": [snow] * n, "snow_depth": [0.12] * n,
                   "cloud_cover": [100] * n, "wind_speed_10m": [6] * n},
        "daily": {"time": [now.strftime("%Y-%m-%d")], "sunrise": [now.strftime("%Y-%m-%dT06:58")],
                  "sunset": [now.strftime("%Y-%m-%dT16:04")]},
    }


def test_message_shape():
    now = datetime(2026, 12, 10, 14, 30, tzinfo=TZ)
    msgs, rec = sd.build(fake_json(now), now.timestamp())
    lines = msgs[0].split("\n")
    s = lines[0].split("\t")
    assert s[0] == "s" and len(s) == 45            # snowday.h reads 45 fields
    assert s[11] == "418" and s[12] == "964"         # sunrise / sunset minutes
    assert float(s[24]) == 1.0                       # snowfall rate cm/h from the 15-minute value
    assert float(s[25]) == 12.0                      # modelled depth, cm
    h = lines[1].split("\t")
    assert h[0] == "h" and len(h[2].split(",")) == 36
    assert lines[2].startswith("ev\t")
    assert rec["plows24"] >= 1 and rec["storm_cm"] > 20
    assert s[44] == "1"                              # December: wreaths


def test_flurries_are_not_zero():
    now = datetime(2026, 12, 10, 14, 30, tzinfo=TZ)
    j = fake_json(now, snow=0.0)
    msgs, rec = sd.build(j, now.timestamp())
    assert rec["snow_cmh"] == 0.05                   # weather code says snow, the model rounds to nothing
