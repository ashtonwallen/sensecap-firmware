"""The storms in the Famous Storms firmware: when, where, and how to follow each low. Used by storms_fetch.py (what to
download) and storms_pack.py (what to put in the firmware)."""
from dataclasses import dataclass
from datetime import datetime, timezone
from math import asin, atan2, cos, degrees, hypot, radians, sin

MAP_W, MAP_H = 480, 408
EARTH_MI = 3958.8


def utc(s: str) -> datetime:
    return datetime.strptime(s, "%Y-%m-%d %H").replace(tzinfo=timezone.utc)


@dataclass
class Storm:
    id: str
    lat: float                   # centre of the map
    lon: float
    half: float                  # miles from the centre to the left and right edges
    start: str                   # first hour, UTC
    hours: int
    seed: tuple                  # (hour, lat, lon) of the low at one moment; storms_pack.py follows it from there
    low: tuple | None = None     # first and last hour the low is marked, if not all of them
    reach: float = 2.2           # how far (degrees) the low may jump in an hour
    pull: float = 0.8            # hPa a degree that count against a jump

    @property
    def t0(self) -> datetime:
        return utc(self.start)

    # The map is a stereographic one about its centre, so storms keep their round shape at any latitude.
    def xy(self, lat: float, lon: float):
        """Screen position, and the cosine of the angle between the place and the centre."""
        a, b, c = radians(lat), radians(self.lat), radians(lon - self.lon)
        cosd = sin(b) * sin(a) + cos(b) * cos(a) * cos(c)
        k = 2 / max(1e-6, 1 + cosd) * EARTH_MI * (MAP_W / 2) / self.half
        return (MAP_W / 2 + k * cos(a) * sin(c),
                MAP_H / 2 - k * (cos(b) * sin(a) - sin(b) * cos(a) * cos(c)), cosd)

    def latlon(self, x: float, y: float):
        u = (x - MAP_W / 2) * self.half / (MAP_W / 2) / EARTH_MI
        v = (MAP_H / 2 - y) * self.half / (MAP_W / 2) / EARTH_MI
        rho = hypot(u, v)
        if rho < 1e-12:
            return self.lat, self.lon
        c, b = 2 * atan2(rho, 2), radians(self.lat)
        lat = asin(cos(c) * sin(b) + v * sin(c) * cos(b) / rho)
        lon = atan2(u * sin(c), rho * cos(b) * cos(c) - v * sin(b) * sin(c))
        return degrees(lat), self.lon + degrees(lon)

    def box(self, pad_px: int = 24, pad_deg: float = 1.0):
        """South, west, north, east of everything on the map and a little around it."""
        edge = [(x, y) for x in range(-pad_px, MAP_W + pad_px + 1, 24) for y in (-pad_px, MAP_H + pad_px)]
        edge += [(x, y) for y in range(-pad_px, MAP_H + pad_px + 1, 24) for x in (-pad_px, MAP_W + pad_px)]
        p = [self.latlon(x, y) for x, y in edge]
        return (min(a for a, _ in p) - pad_deg, min(b for _, b in p) - pad_deg,
                max(a for a, _ in p) + pad_deg, max(b for _, b in p) + pad_deg)


STORMS = [
    Storm("dday1944", 55.5, -6.0, 850, "1944-06-03 12", 84, (42, 61.2, -4.5), (0, 66)),
    Storm("gale1950", 40.0, -79.0, 750, "1950-11-24 00", 78, (36, 39.5, -77.0), (18, 77)),
    Storm("flood1953", 56.0, -2.0, 750, "1953-01-30 00", 72, (42, 54.5, 5.2), (4, 64)),
    Storm("vera1959", 31.5, 136.0, 800, "1959-09-24 12", 66, (42, 32.0, 135.2)),
    Storm("columbus1962", 44.0, -128.0, 750, "1962-10-11 06", 54, (36, 42.0, -126.8), (18, 50)),
    Storm("fitz1975", 45.5, -87.0, 700, "1975-11-09 00", 66, (42, 48.2, -86.0), (8, 55)),
    Storm("bliz78", 41.0, -71.0, 600, "1978-02-05 12", 66, (36, 39.5, -73.5), (8, 65)),
    Storm("tip1979", 19.5, 132.5, 900, "1979-10-10 12", 90, (42, 16.8, 137.8)),
    Storm("gs1987", 50.5, -4.0, 600, "1987-10-14 18", 50, (33, 51.2, -2.5), (6, 47)),
    Storm("perfect1991", 39.0, -62.0, 750, "1991-10-28 12", 108, (54, 39.5, -66.2), (14, 107)),
    Storm("braer1993", 58.0, -20.0, 950, "1993-01-09 00", 84, (36, 61.0, -15.8), (16, 78)),
    Storm("super1993", 36.0, -79.0, 850, "1993-03-12 06", 63, (36, 37.0, -76.5), (8, 62)),
    Storm("katrina2005", 28.5, -86.0, 600, "2005-08-25 12", 114, (78, 26.2, -88.5)),
    Storm("yasi2011", -17.0, 150.0, 650, "2011-01-31 12", 69, (48, -17.5, 146.5)),
    Storm("sandy2012", 34.5, -73.0, 1000, "2012-10-25 12", 132, (102, 38.2, -72.8), (0, 126)),
    Storm("bomb2018", 39.5, -70.0, 800, "2018-01-03 06", 60, (36, 39.2, -69.8), (6, 59)),
]


@dataclass
class Text:
    """What the screen says. `zone`: hours from UTC and the clock's name there and then. `facts`: lines of the card,
    at most 31 letters. `notes`: (UTC time, at most 38 letters). `places`: (name, lat, lon); a name starting with *
    is a ship or a spot that matters, drawn brighter."""
    name: str
    zone: tuple
    facts: list
    notes: list
    places: list


NE_US = [("BOSTON", 42.36, -71.06), ("NEW YORK", 40.71, -74.01), ("WASHINGTON", 38.9, -77.04)]

# Sources for the facts: the National Hurricane Center's reports on Katrina and Sandy; National Weather Service,
# NCEI and WPC pages on 1950, 1975, 1978, 1993 and 2018; NOAA AOML on Tip; the Met Office on 1987; Japan's Cabinet
# Office on Vera; otherwise the storm's Wikipedia article.
# {low} is the lowest pressure in ERA5, which is what the map shows.
TEXT = {
    "dday1944": Text("D-DAY STORM", (2, "DBST"), [
        "JUNE 1944, WESTERN EUROPE", "LOW {low} MB ON THE MAP", "LANDINGS DUE ON JUNE 5,", "PUT OFF TO JUNE 6",
        "FORECAST BY JAMES STAGG"], [
        ("06-03 12", "INVASION PLANNED FOR JUNE 5"),
        ("06-03 19.5", "FORECASTERS WARN OF WIND AND CLOUD"),
        ("06-04 02.25", "LANDINGS PUT OFF A DAY"),
        ("06-04 19", "FORECASTERS SEE A BREAK COMING"),
        ("06-05 02.25", "EISENHOWER ORDERS THE LANDINGS"),
        ("06-06 04.5", "TROOPS LAND IN NORMANDY")],
        [("*NORMANDY", 49.35, -0.9), ("LONDON", 51.51, -0.13), ("DUBLIN", 53.35, -6.26), ("PARIS", 48.86, 2.35)]),
    "gale1950": Text("GREAT APPALACHIAN STORM", (-5, "EST"), [
        "NOVEMBER 1950, EASTERN US", "LOW {low} MB ON THE MAP", "62 IN OF SNOW, COBURN CREEK WV", "160 MPH, MOUNT WASHINGTON",
        "AT LEAST 160 DEATHS"], [
        ("11-24 00", "ARCTIC AIR MOVES INTO THE EAST"),
        ("11-25 06", "LOW DEEPENS OVER THE CAROLINAS"),
        ("11-25 15", "NEW YORK: GUST OF 94 MPH"),
        ("11-25 22", "PITTSBURGH: 30 INCHES OF SNOW"),
        ("11-26 04", "LOW TURNS WEST OVER OHIO"),
        ("11-26 18", "WEST VIRGINIA: OVER 50 INCHES OF SNOW")],
        [("NEW YORK", 40.71, -74.01), ("PITTSBURGH", 40.44, -80.0), ("ATLANTA", 33.75, -84.39), ("BOSTON", 42.36, -71.06),
         ("CHICAGO", 41.88, -87.63)]),
    "flood1953": Text("NORTH SEA FLOOD", (0, "GMT"), [
        "JANUARY 31, 1953", "LOW {low} MB ON THE MAP", "1,836 DEAD IN THE NETHERLANDS", "307 DEAD IN ENGLAND",
        "SEA 18 FT ABOVE ITS MEAN LEVEL"], [
        ("01-30 06", "LOW DEEPENS SOUTH OF ICELAND"),
        ("01-31 07.75", "FERRY PRINCESS VICTORIA SAILS"),
        ("01-31 14", "PRINCESS VICTORIA SINKS: 135 DEAD"),
        ("01-31 17", "NORTHWEST GALE OVER THE NORTH SEA"),
        ("01-31 21", "FLOODS ALONG THE EAST OF ENGLAND"),
        ("02-01 02", "DIKES BREAK IN ZEELAND"),
        ("02-01 15", "SECOND HIGH WATER, MORE DIKES BREAK")],
        [("*ZEELAND", 51.55, 3.9), ("LONDON", 51.51, -0.13), ("EDINBURGH", 55.95, -3.19), ("OSLO", 59.91, 10.75),
         ("PARIS", 48.86, 2.35)]),
    "vera1959": Text("TYPHOON VERA", (9, "JST"), [
        "SEPTEMBER 1959, JAPAN", "LOW 895 MB, {low} ON THE MAP", "920 MB AT LANDFALL", "13 FT SURGE AT NAGOYA",
        "5,098 DEAD OR MISSING"], [
        ("09-24 12", "MEASURED AT 895 MB THE DAY BEFORE"),
        ("09-25 12", "HEADING FOR HONSHU"),
        ("09-26 09", "LANDFALL ON THE KII PENINSULA"),
        ("09-26 12.5", "NAGOYA: SEA 13 FEET ABOVE NORMAL"),
        ("09-26 15.5", "OUT OVER THE SEA OF JAPAN")],
        [("*NAGOYA", 35.18, 136.9), ("TOKYO", 35.68, 139.69), ("NAHA", 26.21, 127.68), ("SEOUL", 37.57, 126.98)]),
    "columbus1962": Text("COLUMBUS DAY STORM", (-8, "PST"), [
        "OCTOBER 12, 1962, PACIFIC NW", "LOW ABOUT 960 MB, {low} ON MAP", "145 MPH AT CAPE BLANCO", "11 BILLION BOARD FT OF TREES",
        "AT LEAST 46 DEATHS"], [
        ("10-11 06", "REMAINS OF TYPHOON FREDA"),
        ("10-12 12", "LOW TURNS NORTH AND DEEPENS"),
        ("10-12 20", "CAPE BLANCO: GUSTS OVER 145 MPH"),
        ("10-13 01", "PORTLAND: GUST OF 116 MPH"),
        ("10-13 06", "LOW REACHES VANCOUVER ISLAND")],
        [("PORTLAND", 45.52, -122.68), ("SEATTLE", 47.61, -122.33), ("SAN FRANCISCO", 37.77, -122.42),
         ("VANCOUVER", 49.28, -123.12)]),
    "fitz1975": Text("EDMUND FITZGERALD", (-5, "EST"), [
        "NOVEMBER 10, 1975, LAKE SUPERIOR", "LOW {low} MB ON THE MAP", "WAVES ABOUT 25 FT", "SANK IN 530 FT OF WATER",
        "ALL 29 CREW LOST"], [
        ("11-09 08", "LOW MOVES NORTHEAST FROM OKLAHOMA"),
        ("11-09 20.25", "FITZGERALD LEAVES SUPERIOR, WISCONSIN"),
        ("11-10 00", "GALE WARNING FOR LAKE SUPERIOR"),
        ("11-10 07", "GALE WARNING RAISED TO STORM WARNING"),
        ("11-10 12", "LOW NEAR MARQUETTE, 982 MB"),
        ("11-10 20.5", "FITZGERALD REPORTS DAMAGE AND A LIST"),
        ("11-11 00.17", "LAST CALL: WE ARE HOLDING OUR OWN"),
        ("11-11 01", "FITZGERALD LOST WITH 29 CREW")],
        [("*FITZGERALD", 46.99, -85.11), ("DULUTH", 46.79, -92.1), ("CHICAGO", 41.88, -87.63), ("DETROIT", 42.33, -83.05),
         ("TORONTO", 43.65, -79.38), ("MINNEAPOLIS", 44.98, -93.27)]),
    "bliz78": Text("BLIZZARD OF 1978", (-5, "EST"), [
        "FEBRUARY 6 TO 7, 1978", "LOW {low} MB ON THE MAP", "BOSTON 27.1 IN OF SNOW", "PROVIDENCE 27.6 IN OF SNOW",
        "99 DEATHS IN NEW ENGLAND"], [
        ("02-05 21", "LOW FORMS OFF SOUTH CAROLINA"),
        ("02-06 15", "SNOW STARTS IN NEW ENGLAND"),
        ("02-06 19", "BLIZZARD IN BOSTON, 2 TO 6 PM"),
        ("02-07 00", "3,500 CARS STUCK ON ROUTE 128"),
        ("02-07 06", "LOW STALLS SOUTH OF NEW ENGLAND"),
        ("02-07 15", "COAST FLOODED FOUR TIDES IN A ROW"),
        ("02-08 00", "SNOW ENDS: BOSTON 27.1 INCHES")],
        [("BOSTON", 42.36, -71.06), ("NEW YORK", 40.71, -74.01), ("PORTLAND", 43.66, -70.26), ("HALIFAX", 44.65, -63.58),
         ("WASHINGTON", 38.9, -77.04), ("MONTREAL", 45.5, -73.57)]),
    "tip1979": Text("TYPHOON TIP", (9, "JST"), [
        "OCTOBER 1979, WEST PACIFIC", "LOW 870 MB, {low} ON THE MAP", "WINDS OF 190 MPH", "GALES 675 MILES FROM THE EYE",
        "99 DEATHS, MOSTLY IN JAPAN"], [
        ("10-10 12", "TYPHOON TIP, WEST OF GUAM"),
        ("10-12 04", "MEASURED AT 870 MB, LOWEST ON RECORD"),
        ("10-12 16", "GALES OUT TO 675 MILES FROM THE EYE"),
        ("10-13 12", "LARGEST TROPICAL CYCLONE ON RECORD"),
        ("10-14 00", "IT REACHED JAPAN ON OCTOBER 19")],
        [("MANILA", 14.6, 120.98), ("NAHA", 26.21, 127.68), ("GUAM", 13.44, 144.79), ("TAIPEI", 25.03, 121.57)]),
    "gs1987": Text("GREAT STORM OF 1987", (0, "GMT"), [
        "OCTOBER 16, 1987, ENGLAND", "LOW 953 MB, {low} ON THE MAP", "115 MPH AT SHOREHAM, SUSSEX", "15 MILLION TREES DOWN",
        "18 DEATHS IN ENGLAND"], [
        ("10-15 06.5", "GALE WARNING FOR THE CHANNEL"),
        ("10-15 12", "LOW IN THE BAY OF BISCAY"),
        ("10-15 18", "LOW DEEPENS WEST OF BRITTANY"),
        ("10-16 00", "LOW OVER THE WESTERN CHANNEL"),
        ("10-16 01", "GRANVILLE, NORMANDY: 135 MPH"),
        ("10-16 03", "SHOREHAM, SUSSEX: 115 MPH"),
        ("10-16 05.5", "LOW REACHES THE HUMBER"),
        ("10-16 08", "15 MILLION TREES DOWN IN ENGLAND")],
        [("LONDON", 51.51, -0.13), ("PARIS", 48.86, 2.35), ("DUBLIN", 53.35, -6.26), ("BREST", 48.39, -4.49),
         ("AMSTERDAM", 52.37, 4.9)]),
    "perfect1991": Text("PERFECT STORM", (-5, "EST"), [
        "OCTOBER 1991, NORTH ATLANTIC", "LOW 972 MB, {low} ON THE MAP", "39 FT SEAS OFF CAPE COD", "ANDREA GAIL LOST, 6 CREW",
        "13 DEATHS IN ALL"], [
        ("10-28 12", "LOW FORMS EAST OF NOVA SCOTIA"),
        ("10-28 23", "LAST CALL FROM THE ANDREA GAIL"),
        ("10-29 15", "HURRICANE GRACE IS DRAWN IN"),
        ("10-30 12", "STRONGEST: 972 MB, SOUTH OF HALIFAX"),
        ("10-30 15", "39 FOOT SEAS EAST OF CAPE COD"),
        ("10-31 12", "LOW DRIFTS WEST AND WEAKENS"),
        ("11-01 14", "A HURRICANE FORMS AT ITS CENTER")],
        [("BOSTON", 42.36, -71.06), ("NEW YORK", 40.71, -74.01), ("HALIFAX", 44.65, -63.58), ("BERMUDA", 32.3, -64.78),
         ("ST JOHN'S", 47.56, -52.71), ("CAPE HATTERAS", 35.25, -75.53)]),
    "braer1993": Text("BRAER STORM", (0, "GMT"), [
        "JANUARY 1993, NORTH ATLANTIC", "LOW 914 MB, {low} ON THE MAP", "DEEPEST ATLANTIC WINTER STORM", "120 MPH AT NORTH RONA",
        "TANKER BRAER BROKEN UP"], [
        ("01-09 00", "LOW FROM SOUTHEAST OF NEWFOUNDLAND"),
        ("01-09 12", "LOW DEEPENS FAST"),
        ("01-09 21", "TWO LOWS MERGE"),
        ("01-10 11", "DEEPEST NORTH ATLANTIC WINTER STORM"),
        ("01-10 21", "120 MPH GUSTS NORTH OF SCOTLAND"),
        ("01-11 08", "TANKER BRAER BREAKS UP, SHETLAND")],
        [("*SHETLAND", 60.0, -1.3), ("REYKJAVIK", 64.15, -21.94), ("LONDON", 51.51, -0.13), ("DUBLIN", 53.35, -6.26)]),
    "super1993": Text("STORM OF THE CENTURY", (-5, "EST"), [
        "MARCH 1993, EASTERN US", "LOW 960 MB, {low} ON THE MAP", "56 IN OF SNOW, MT LECONTE TN", "12 FT SURGE IN FLORIDA",
        "208 DEATHS IN THE US"], [
        ("03-12 12", "LOW FORMS IN THE GULF OF MEXICO"),
        ("03-13 05", "SQUALL LINE HITS FLORIDA AND CUBA"),
        ("03-13 09", "12 FOOT SURGE IN TAYLOR COUNTY"),
        ("03-13 15", "SNOW FROM ALABAMA TO PENNSYLVANIA"),
        ("03-13 20", "AIRPORTS CLOSE ALONG THE EAST COAST"),
        ("03-14 01", "LOW OVER CHESAPEAKE BAY, 960 MB"),
        ("03-14 12", "SYRACUSE: 43 INCHES OF SNOW")],
        [("NEW YORK", 40.71, -74.01), ("WASHINGTON", 38.9, -77.04), ("BIRMINGHAM", 33.52, -86.8), ("TAMPA", 27.95, -82.46),
         ("BOSTON", 42.36, -71.06), ("CHICAGO", 41.88, -87.63)]),
    "katrina2005": Text("HURRICANE KATRINA", (-5, "CDT"), [
        "AUGUST 2005, GULF COAST", "LOW 902 MB, {low} ON THE MAP", "WINDS OF 175 MPH AT PEAK", "27.8 FT SURGE, PASS CHRISTIAN",
        "1,392 DEATHS"], [
        ("08-25 12", "NEARING FLORIDA"),
        ("08-25 22.5", "LANDFALL NEAR MIAMI, 80 MPH"),
        ("08-27 12", "CATEGORY 3 IN THE GULF"),
        ("08-28 12", "CATEGORY 5"),
        ("08-28 18", "MEASURED PEAK: 902 MB AND 175 MPH"),
        ("08-29 11.2", "LANDFALL AT BURAS, LOUISIANA"),
        ("08-29 14.75", "28 FOOT SURGE AT PASS CHRISTIAN"),
        ("08-29 18", "LEVEES FAIL, NEW ORLEANS FLOODS")],
        [("*NEW ORLEANS", 29.95, -90.07), ("MIAMI", 25.76, -80.19), ("TAMPA", 27.95, -82.46), ("HAVANA", 23.11, -82.37),
         ("HOUSTON", 29.76, -95.37), ("ATLANTA", 33.75, -84.39)]),
    "yasi2011": Text("CYCLONE YASI", (10, "AEST"), [
        "FEBRUARY 2011, QUEENSLAND", "LOW 929 MB, {low} ON THE MAP", "GUSTS NEAR 180 MPH", "SPINS CLOCKWISE, AS STORMS",
        "SOUTH OF THE EQUATOR DO"], [
        ("01-31 12", "CROSSING THE CORAL SEA"),
        ("02-02 00", "HEADING FOR QUEENSLAND"),
        ("02-02 14", "LANDFALL NEAR MISSION BEACH"),
        ("02-02 15", "TULLY MEASURES 929 MB IN THE EYE"),
        ("02-03 00", "INLAND AND WEAKENING")],
        [("*MISSION BEACH", -17.87, 146.1), ("CAIRNS", -16.92, 145.77), ("PORT MORESBY", -9.44, 147.18),
         ("MACKAY", -21.14, 149.19)]),
    "sandy2012": Text("HURRICANE SANDY", (-4, "EDT"), [
        "OCTOBER 2012, EAST COAST", "LOW 940 MB, {low} ON THE MAP", "GALES 1,000 MILES ACROSS", "14 FT TIDE AT THE BATTERY",
        "147 DIRECT DEATHS"], [
        ("10-25 12", "CROSSING THE BAHAMAS"),
        ("10-28 00", "MOVING NORTHEAST, OFF THE CAROLINAS"),
        ("10-29 09", "TURNS TOWARD THE COAST"),
        ("10-29 18", "MEASURED LOW: 940 MB"),
        ("10-29 23.5", "LANDFALL AT BRIGANTINE, NEW JERSEY"),
        ("10-30 01.4", "NEW YORK: SEA 9 FEET ABOVE THE TIDE"),
        ("10-30 12", "WEST VIRGINIA: UP TO 36 IN OF SNOW")],
        [("NEW YORK", 40.71, -74.01), ("WASHINGTON", 38.9, -77.04), ("MIAMI", 25.76, -80.19), ("BERMUDA", 32.3, -64.78),
         ("BOSTON", 42.36, -71.06), ("CAPE HATTERAS", 35.25, -75.53)]),
    "bomb2018": Text("BOMB CYCLONE", (-5, "EST"), [
        "JANUARY 4, 2018, EAST COAST", "LOW 950 MB, {low} ON THE MAP", "FELL 53 MB IN A DAY", "BOSTON TIDE OF 15.16 FT",
        "22 DEATHS"], [
        ("01-03 13", "SNOW IN TALLAHASSEE, FLORIDA"),
        ("01-03 21", "BLIZZARD WARNINGS, VIRGINIA TO MAINE"),
        ("01-04 04", "LOW DEEPENS OFF THE CAROLINAS"),
        ("01-04 14", "LOW DOWN TO 952 MB"),
        ("01-04 18", "BOSTON: HIGHEST TIDE ON RECORD"),
        ("01-05 01", "NOVA SCOTIA: GUST OF 126 MPH")],
        [("BOSTON", 42.36, -71.06), ("NEW YORK", 40.71, -74.01), ("HALIFAX", 44.65, -63.58), ("WASHINGTON", 38.9, -77.04),
         ("CHARLESTON", 32.78, -79.93), ("BERMUDA", 32.3, -64.78)]),
}
