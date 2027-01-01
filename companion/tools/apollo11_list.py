"""What Apollo 11 (firmware/apollo11.h) shows besides the words and the path: the photographs, the flight plan as it was
flown, and the moments in the menu.

Photographs: NASA's own, from images.nasa.gov. An exact second comes from what was being said at the time, or from the
flight path when NASA's caption gives a distance. Where only the day or the part of the flight is known the time is
marked about, and the screen says so. Captions are short descriptions of what is in the picture.

Plan: read from figure 3-1 ("Flight plan activities") and tables 3-I and 7-II of the Apollo 11 Mission Report,
MSC-00171, November 1969. The figure is a chart, so times taken from it are good to about five minutes."""
from dataclasses import dataclass


def s(t: str) -> int:
    """'109:24:48', '-3:05' or '28:51' as seconds of mission time; hours first, seconds optional."""
    neg = t.startswith("-")
    p = [int(x) for x in t.lstrip("-").split(":")] + [0]
    v = p[0] * 3600 + p[1] * 60 + p[2]
    return -v if neg else v


@dataclass
class Photo:
    id: str
    t: int
    about: bool
    caption: str
    x: float = 0.5      # which part of the picture the square is cut from, 0 left or top to 1 right or bottom
    y: float = 0.5
    zoom: float = 1.0   # the square's side as a share of the picture's shorter side
    drop: float = 0.0   # how far the picture is moved down, with black sky above, as a share of its height


def P(id, t, caption, x=0.5, y=0.5, zoom=1.0, drop=0.0):
    return Photo(id, s(t.lstrip("~")), t.startswith("~"), caption, x, y, zoom, drop)


PHOTOS = [
    P("KSC-69PC-368", "~-4:20", "Breakfast before launch"),
    P("ksc-69pc-377", "~-3:50", "Armstrong suiting up"),
    P("KSC-69PC-373", "~-3:40", "Collins and a suit technician"),
    P("ksc-69pc-382", "~-3:30", "Aldrin suiting up"),
    P("S69-39956", "~-3:05", "Leaving for the launch pad"),
    P("KSC-69PC-399", "~-2:38", "Crossing to the spacecraft", y=0.8),
    P("KSC-69PC-401", "~-0:30", "Reporters at the press site"),
    P("S69-39529", "~0:00:03", "Liftoff"),
    P("KSC-69PC-391", "~0:00:08", "Apollo 11 passing the tower", y=0.3),
    P("ksc-69pc-395", "~0:00:12", "Apollo 11 clearing the tower", y=0.3),
    P("KSC-69PC-397", "~0:00:20", "Apollo 11 and the flag", y=0.4),
    P("ksc-69pc-379", "~0:00:45", "Lyndon Johnson and Spiro Agnew watching"),
    P("KSC-69PC-387", "~0:01:05", "Launch Control watching"),
    P("S69-39957", "~0:01:30", "Apollo 11 from a tracking aircraft"),
    P("S69-39958", "~0:02:42", "First stage dropping away"),
    P("as11-36-5299", "~3:05", "Earth after leaving orbit"),
    P("as11-36-5337", "3:53:02", "Earth from 11,500 miles"),
    P("as11-36-5355", "22:57", "Earth from 113,000 miles", zoom=0.62),
    P("S69-39532", "~55:45", "Aldrin on television"),
    P("as11-36-5390", "~56:20", "Aldrin inside Eagle"),
    P("as11-36-5389", "~56:50", "Controls and a film camera in Eagle"),
    P("as11-42-6179", "71:37", "The Sun's corona behind the Moon", 0.53, 0.5, 0.7),
    P("S69-39541", "~78:39", "The Moon on television"),
    P("as11-44-6552", "~80:34", "Earthrise"),
    P("as11-42-6285", "~82:33", "Crater on the far side"),
    P("as11-44-6550", "~94:22", "Earthrise"),
    P("as11-42-6237", "~96:45", "Theophilus crater"),
    P("as11-43-6412", "~97:57", "Highlands on the far side"),
    P("as11-37-5437", "~98:42", "The way to the landing site"),
    P("as11-44-6581", "~100:20", "Eagle after undocking"),
    P("as11-37-5445", "~100:33", "Columbia over the Sea of Fertility"),
    P("as11-44-6584", "~100:41", "Eagle moving away from Columbia"),
    P("as11-37-5448", "~102:38", "Columbia above the Sea of Tranquility"),
    P("as11-37-5458", "~102:58", "From Eagle's window after landing"),
    P("S69-39593", "~109:21", "Mission Control during the moonwalk"),
    P("S69-39562", "~109:28", "The moonwalk on television"),
    P("as11-40-5863", "~109:40:30", "Aldrin coming out of the hatch"),
    P("as11-40-5866", "~109:41:50", "Aldrin at the top of the ladder"),
    P("as11-40-5868", "~109:42:30", "Aldrin on the ladder"),
    P("as11-40-5899", "~109:53", "The plaque on Eagle", zoom=0.8),
    P("as11-40-5873", "~110:04", "Aldrin beside the solar wind sheet", drop=0.05),
    P("as11-40-5874", "~110:10", "Aldrin and the flag"),
    P("as11-40-5878", "~110:25", "Aldrin's bootprint"),
    P("as11-40-5903", "~110:28", "Aldrin near Eagle", drop=0.17),
    P("as11-40-5915", "~110:36", "Eagle on the Moon", drop=0.08),
    P("as11-40-5917", "~110:39", "One of Eagle's footpads"),
    P("as11-40-5927", "~110:54", "Aldrin unloading the experiments", drop=0.09),
    P("as11-40-5942", "~110:57", "Aldrin carrying the experiments", drop=0.1),
    P("as11-40-5948", "~111:03", "Aldrin with the seismometer"),
    P("as11-40-5964", "~111:13", "Aldrin hammering a core tube", drop=0.16),
    P("as11-37-5528", "~112:20", "Armstrong after the moonwalk"),
    P("as11-37-5545", "~112:30", "The flag from Eagle's window"),
    P("as11-44-6609", "~121:31", "Daedalus crater on the far side"),
    P("as11-44-6626", "~127:45", "Eagle coming back"),
    P("as11-44-6642", "~127:53", "Eagle and Earth"),
    P("as11-36-5365", "~128:02", "Docking target on Eagle"),
    P("as11-44-6667", "138:57", "The Moon from 11,500 miles"),
    P("S69-39724", "~155:47", "Aldrin on television"),
    P("as11-44-6689", "~178:00", "Earth on the way home"),
    P("KSC-69PC-466", "~195:20", "Splashdown"),
    P("s69-21698", "~196:05", "Waiting for the helicopter"),
    P("S69-40753", "~196:23", "On the USS Hornet"),
    P("S69-40302", "~196:32", "Mission Control celebrating"),
    P("S69-21365", "~196:56", "President Nixon and the crew"),
]

# What the crew were doing, from the chart; each lasts until the next.
PLAN = [(s(a), b) for a, b in (
    ("-1:31", "Countdown"), ("0:00", "Launch"), ("0:12", "Earth orbit"), ("0:32", "Systems checks"),
    ("1:50", "Getting ready to leave orbit"), ("2:44:16", "Translunar injection"), ("2:50:03", "Leaving Earth"),
    ("3:17:05", "Separation from third stage"), ("3:24:03", "Docked with Eagle"), ("4:16:59", "Eagle pulled free"),
    ("4:40:02", "Evasive maneuver"), ("4:41", "Coasting to the Moon"), ("10:57", "Starting the slow roll"),
    ("11:32", "Eating"), ("12:11", "Sleep"), ("22:28", "Eating"), ("23:20", "Coasting to the Moon"),
    ("24:02", "Stopping the slow roll"), ("24:18", "Fuel cell purge"), ("24:30", "Coasting to the Moon"),
    ("26:44:59", "Course correction"), ("26:46", "Coasting to the Moon"), ("27:58", "Eating"),
    ("28:51", "Coasting to the Moon"), ("30:27", "Television"), ("30:45", "Coasting to the Moon"),
    ("33:59", "Television"), ("34:36", "Fuel cell purge"), ("35:00", "Starting the slow roll"), ("35:30", "Eating"),
    ("36:28", "Coasting to the Moon"), ("36:55", "Sleep"), ("47:55", "Eating"), ("48:50", "Coasting to the Moon"),
    ("51:56", "Fuel cell purge"), ("52:05", "Eating"), ("52:55", "Coasting to the Moon"), ("55:08", "Television"),
    ("55:48", "Inspecting Eagle"), ("57:55", "Returning to Columbia"), ("58:10", "Starting the slow roll"),
    ("59:01", "Eating"), ("60:00", "Coasting to the Moon"), ("60:25", "Sleep"), ("71:00", "Eating"),
    ("71:56", "Coasting to the Moon"), ("72:10", "Stopping the slow roll"), ("72:20", "Coasting to the Moon"),
    ("74:30", "Getting ready for lunar orbit"), ("75:49:50", "Lunar orbit insertion"), ("75:55:48", "Lunar orbit"),
    ("77:06", "Eating"), ("78:24", "Television"), ("79:00", "Lunar orbit"), ("80:11:37", "Second orbit burn"),
    ("80:12:30", "Lunar orbit"), ("81:10", "Checking Eagle"), ("83:32", "Returning to Columbia"), ("84:33", "Eating"),
    ("85:28", "Sleep"), ("93:40", "Lunar orbit"), ("94:00", "Eating"), ("95:00", "Lunar orbit"),
    ("96:11", "Moving into Eagle"), ("96:26", "Checking Eagle"), ("100:12", "Undocking"), ("100:20", "Flying apart"),
    ("100:39:53", "Separation maneuver"), ("100:42", "Lunar orbit"), ("101:36:14", "Descent orbit insertion"),
    ("101:37", "Coasting down to 50,000 feet"), ("102:33:05", "Powered descent"), ("102:45:40", "Landed on the Moon"),
    ("102:52", "Postlanding checks"), ("105:00", "Eating"), ("106:08", "Getting ready to go outside"),
    ("109:07:33", "Moonwalk"), ("111:39:13", "Back inside Eagle"), ("112:13", "Photographing from Eagle"),
    ("112:49", "Eating"), ("114:07", "Throwing out equipment"), ("114:16", "Sleep"),
    ("121:18", "Getting ready for liftoff"), ("124:22:01", "Lunar liftoff"), ("124:29:16", "Chasing Columbia"),
    ("128:03:00", "Docking"), ("128:10", "Moving back to Columbia"), ("130:09:31", "Eagle let go"),
    ("130:15", "Lunar orbit"), ("130:31", "Eating"), ("131:27", "Lunar orbit"), ("133:29", "Fuel cell purge"),
    ("133:45", "Getting ready for return"), ("135:23:42", "Transearth injection"),
    ("135:26:13", "Coasting to Earth"), ("137:00", "Eating"), ("137:59", "Sleep"), ("147:56", "Coasting to Earth"),
    ("148:13", "Eating"), ("148:57", "Coasting to Earth"), ("149:06", "Stopping the slow roll"),
    ("149:16", "Coasting to Earth"), ("150:29:57", "Course correction"), ("150:31", "Coasting to Earth"),
    ("152:57", "Eating"), ("154:00", "Coasting to Earth"), ("155:36", "Television"), ("155:57", "Coasting to Earth"),
    ("158:58", "Eating"), ("160:00", "Coasting to Earth"), ("160:38", "Sleep"), ("171:00", "Eating"),
    ("172:05", "Coasting to Earth"), ("175:00", "Eating"), ("175:55", "Coasting to Earth"), ("177:32", "Television"),
    ("177:50", "Coasting to Earth"), ("181:00", "Eating"), ("182:00", "Sleep"), ("190:04", "Eating"),
    ("190:52", "Getting ready for entry"), ("194:49:13", "Service module let go"), ("195:03:06", "Entering the atmosphere"),
    ("195:18:35", "Splashdown"), ("195:25", "Recovery"), ("196:21", "On the USS Hornet"))]

# The menu's jumps; each lands a little before the thing itself.
MOMENTS = [(s(a), b) for a, b in (
    ("-0:03:10", "Launch"), ("2:43", "Translunar injection"), ("55:07:30", "Television tour"),
    ("75:37:50", "Lunar orbit"), ("102:32", "Landing"), ("109:18:30", "First step"),
    ("110:08", "Flag"), ("124:20", "Lunar liftoff"), ("127:50", "Docking"),
    ("135:22:30", "Leaving the Moon"), ("195:02", "Splashdown"), ("196:54:55", "President Nixon"))]
START, END = s("-1:30:55"), s("197:46")
FIRST = s("-0:03:10")       # where the mission starts on a new board

# Eagle's height in feet as it was called out on the way down: by Public Affairs from the controllers' screens, then by
# Aldrin from the instruments. The last is the contact light.
DESCENT = [(s(a), b) for a, b in (
    ("102:32:14", 46000), ("102:35:04", 47000), ("102:37:13", 40000), ("102:38:32", 33500), ("102:39:08", 27000),
    ("102:39:50", 21000), ("102:40:27", 16300), ("102:40:53", 13500), ("102:41:14", 9200), ("102:41:54", 5200),
    ("102:42:08", 4200), ("102:42:17", 3000), ("102:42:31", 2000), ("102:42:43", 1400), ("102:43:01", 750),
    ("102:43:07", 700), ("102:43:11", 600), ("102:43:15", 540), ("102:43:26", 400), ("102:43:32", 350),
    ("102:43:46", 300), ("102:44:16", 220), ("102:44:24", 200), ("102:44:31", 160), ("102:44:40", 120),
    ("102:44:45", 100), ("102:44:54", 75), ("102:45:17", 40), ("102:45:21", 30), ("102:45:40", 0))]
