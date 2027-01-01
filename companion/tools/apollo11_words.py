"""What was said during Apollo 11, and when, from NASA's two transcripts of 1969.

Both were typed by NASA for the press during the mission and are kept, as scanned to text, in NASA's history pages
(https://www.nasa.gov/wp-content/uploads/static/history/alsj/a11/a11trans.html): "They have not been corrected; no
copyright is asserted." The words are passed on exactly as they stand there, slips of typing and scanning included;
only line breaks and page headers are taken out. "..." is the typists' own mark for words that could not be made out,
"- -" for somebody being cut off; Public Affairs used "(garble)".

  TEC  Technical Air-to-Ground Voice Transcription: spacecraft and Mission Control, each call timed to the second
  PAO  Apollo 11 Mission Commentary: what Public Affairs told the press in between. Only the tape pages carry a time.
       Its own copy of the radio calls is matched with TEC's, which times the commentary between them; where the
       announcer says the time himself ("This is Apollo Control at 56 hours 5 minutes"), that is used."""
import html
import re
from bisect import bisect_left, bisect_right
from dataclasses import dataclass
from difflib import SequenceMatcher
from pathlib import Path

CACHE = Path(__file__).resolve().parents[2] / "logs/apollo11"
SRC = CACHE / "src"

# who is speaking: the transcript's code, and the plain name put on the screen
WHO = {"CDR": "Armstrong", "CMP": "Collins", "LMP": "Aldrin", "SC": "Apollo 11", "MS": "Crew", "CC": "Houston",
       "F": "Flight Director", "CT": "Comm Tech", "LCC": "Launch Control", "HORNET": "USS Hornet", "R": "Recovery",
       "AB": "Air Boss", "PAO": "Public Affairs"}


@dataclass
class Call:
    t: int            # seconds on the mission clock
    who: str          # transcript's code
    text: str
    where: str = ""   # EAGLE, COLUMBIA, TRANQ as the transcript puts it after the speaker
    sure: bool = True  # False: the time is worked out from the calls around it


def plain(raw: str) -> str:
    raw = re.sub(r"<br\s*/?>", "\n", raw, flags=re.I)
    return html.unescape(re.sub(r"<[^>]+>", "", raw)).replace("\xa0", " ")


def tidy(s: str) -> str:
    return re.sub(r"\s+", " ", s).strip()


STAMP = re.compile(r"^(\d\d) (\d\d) (\d\d) (\d\d)(?:/(?:\d\d ?)+)?\s+(\S.*)?$")
PAGE = re.compile(r"^\(GOSS\s*NET 1\)|^END OF TAPE|^REST PERIOD - NO COMM")


def parse_tec(raw: str) -> list[Call]:
    out: list[Call] = []
    for line in plain(raw).splitlines():
        line = line.strip()
        if not line or PAGE.match(line):
            continue
        m = STAMP.match(line)
        if m:
            d, h, mi, s = (int(x) for x in m.groups()[:4])
            who, where = (m[5] or "").strip(), ""
            w = re.match(r"^(.*?)\s*\(([^)]*)\)\s*$", who)
            if w:
                who, where = w[1].strip(), w[2].strip()
            out.append(Call(((d * 24 + h) * 60 + mi) * 60 + s, who, "", where))
        elif out:
            out[-1].text = tidy(out[-1].text + " " + line)
    return out


# What the typist or the page put among the words: page heads, a footnote, notes of where a new orbit began.
PAGE_IN = re.compile(r"\(G\w+\s*NET 1\)\s*Tape\s*\S+\s*Page\s*\d+"
                     r"|\*\*\*\s*Thre\S* asterisks denote clipping of words? \S+ phrases?\.?"
                     r"|(?:\b\d\d \d\d \d\d )?--? ?(?:BEGIN|END) LUNAR REV \d+")
# A call the scan ran into the one before it: "... with you. 03 06 24 l3 CC Apollo 11, this is Houston."
RUN_IN = re.compile(r"(?:^|\s)([0O][\dlIOhk]) ([\dlIO]{2}) ([\dlIO]{2}) ([\dlIO]{2}) (CC|CDR|CMP|LMP|SC|MS|CT)(?: \((\w+)\))? ")


def split_run_in(calls: list[Call]) -> list[Call]:
    out = []
    for c in calls:
        while m := RUN_IN.search(c.text):
            n = [int(re.sub("[lI]", "1", x).replace("O", "0").replace("h", "4").replace("k", "4")) for x in m.groups()[:4]]
            out.append(Call(c.t, c.who, tidy(c.text[:m.start()]), c.where))
            c = Call(((n[0] * 24 + n[1]) * 60 + n[2]) * 60 + n[3], m[5], c.text[m.end():], m[6] or "")
        out.append(c)
    return [c for c in out if c.text]


def in_order(ts: list[float], slack: float = 10) -> list[int]:
    """The longest run of times that never steps back: what's left out has a slip in its time."""
    tails, idx, prev = [], [], [-1] * len(ts)
    for i, t in enumerate(ts):
        k = bisect_right(tails, t)
        if k and t < tails[k - 1] - slack:
            pass
        prev[i] = idx[k - 1] if k else -1
        if k == len(tails):
            tails.append(t)
            idx.append(i)
        else:
            tails[k] = t
            idx[k] = i
    keep, i = [], idx[-1] if idx else -1
    while i >= 0:
        keep.append(i)
        i = prev[i]
    return keep[::-1]


def tec() -> list[Call]:
    """The air-to-ground calls in order. A call whose time was typed or scanned wrong is put between its neighbours."""
    calls = parse_tec((SRC / "a11transcript_tec.html").read_text(encoding="latin1"))
    return settle(split_run_in(calls))


def settle(calls: list[Call]) -> list[Call]:
    for c in calls:
        c.text = tidy(PAGE_IN.sub("", c.text)).replace("\xef\xbf\xbd", "'").replace("\x92", "'")
    good = set(in_order([c.t for c in calls]))
    last = 0
    for i, c in enumerate(calls):
        if i in good:
            last = i
            continue
        nxt = next((j for j in range(i + 1, len(calls)) if j in good), None)
        a, b = calls[last].t, calls[nxt].t if nxt else calls[last].t + 5
        if abs(c.t - a) <= 10:       # two voices at once: the typist's order, nothing wrong with the time
            c.t = a
        else:
            c.t, c.sure = round(a + (b - a) * (i - last) / ((nxt or i + 1) - last)), False
    return calls


# ---- Public Affairs ---------------------------------------------------------------------------------------------------
HEAD = re.compile(r"GET\s+(T\s*-\s*)?([\dlIO:]+)(\s*min)?\s*-?\s*TAPE\s*(\d+)/(\d+)", re.I)
VOICES = {"PAO": "PAO", "SC": "SC", "CAPCOM": "CC", "CAPCON": "CC"}


@dataclass
class Line:
    tape: int
    page: int
    get: float | None     # the time on the tape page
    who: str
    text: str


def page_time(line: str, last: float) -> float | None:
    """Mission time from a tape page's header, or from its Houston time where that's all there is."""
    m = HEAD.search(line)
    n = [int(re.sub("[lI]", "1", x).replace("O", "0") or 0) for x in m[2].split(":")] if m else []
    if m and m[1]:
        return -60.0 * n[0] if len(n) == 1 else -(n[0] * 60.0 + n[1]) if len(n) == 2 and n[0] > 1 else \
            -(n[0] * 3600.0 + n[1] * 60 + (n[2] if len(n) > 2 else 0))
    if m and any(n):
        return n[0] * 3600.0 + (n[1] * 60 if len(n) > 1 else 0)
    c = re.search(r"CDT\s+(\d+):(\d\d)", line)
    if not c or not int(c[1]):
        return None
    t = int(c[1]) * 3600.0 + int(c[2]) * 60 - (8 * 3600 + 32 * 60)      # liftoff was 8:32 in Houston
    while t < last - 1800:
        t += 12 * 3600
    return t


def parse_pao(raw: str) -> list[Line]:
    out: list[Line] = []
    tape, page, get, who, last = 0, 0, None, "", -6000.0
    for line in plain(raw).splitlines():
        line = tidy(line)
        m = re.search(r"TAPE\s*(\d+)/(\d+)$", line)
        if m:
            new = (int(m[1]), int(m[2]))
            if new[0] != tape or get is None:
                get = page_time(line, last)
                last = get if get is not None and last - 1800 < get < last + 6 * 3600 else last
            if new[0] != tape:
                who = ""
            tape, page = new
            line = tidy(line[:m.start()].split("CDT")[0])
            if len(line) < 3:
                continue
        if not line or line.startswith("END OF TAPE") or line.startswith("APOLLO 1") or line == "(REVISED)":
            continue
        if re.fullmatch(r"[A-Z][A-Z0-9 .'/-]{1,24}", line) and (line in VOICES or len(line) < 14):
            who = line
            out.append(Line(tape, page, get, who, ""))
        elif out and who:
            out[-1].text = tidy(out[-1].text + " " + line)
        else:
            out.append(Line(tape, page, get, "", line))
    return [x for x in out if x.text]


def words(s: str) -> list[str]:
    return re.findall(r"[a-z0-9']+", s.lower())


def tape_times(lines: list[Line]) -> None:
    """The time typed on each tape page, with the mistyped ones replaced by their neighbours'."""
    tapes: dict[int, float | None] = {}
    for x in lines:
        tapes.setdefault(x.tape, x.get)
    ids = sorted(tapes)
    known = [i for i in ids if tapes[i] is not None]
    good = {known[k] for k in in_order([tapes[i] for i in known])}
    for x in lines:
        if x.tape in good:
            x.get = tapes[x.tape]
        else:
            k = bisect_left(known, x.tape)
            near = [g for g in known[max(0, k - 6):k][::-1] if g in good][:1]
            x.get = tapes[near[0]] if near else None


def match(lines: list[Line], calls: list[Call]) -> dict[int, int]:
    """Which call in TEC each radio line of the commentary is: line number -> call number."""
    times = [c.t for c in calls]
    bags = [set(words(c.text)) for c in calls]
    cand, last = [], 0.0
    for i, x in enumerate(lines):
        last = x.get if x.get is not None else last
        if x.who == "PAO" or last < -120:
            continue
        b = set(words(x.text))
        if len(b) < 4:
            continue
        lo, hi = bisect_left(times, last - 1500), bisect_right(times, last + 5400)
        best, where = 0.0, -1
        for k in range(lo, hi):
            n = len(b & bags[k])
            if n < 3:
                continue
            s = n / (len(b) + len(bags[k]) - n)
            if s > best:
                best, where = s, k
        if best >= 0.55:
            cand.append((i, where))
    keep = in_order([c[1] for c in cand])
    return {cand[k][0]: cand[k][1] for k in keep}


SAYS = re.compile(r"(?:Apollo |Mission |Launch )?Control,?\s*(?:Houston,?\s*)?(?:at |now at |we're at )?\s*(\d+) hours?,?"
                  r"(?:\s*and)?,?\s*(\d+) minutes?(?:,?\s*(?:and )?(\d+) seconds?)?", re.I)
MINUS = re.compile(r"T ?(?:minus|-) ?(?:(\d+|one) hours?,?\s*)?(?:(\d+)[ -]minutes?,?\s*(?:and )?)?(?:(\d+) seconds?)?", re.I)
PACE = 14.5     # characters a second, the announcers' speaking pace

# The countdown and the launch, second by second: where a phrase is known to belong, it is put there.
CUES = [("We're 5 minutes, 20 seconds", -320), ("The swing arm now coming back to its", -300), ("T-4 minutes, 50 seconds", -290),
        ("We're now passing the 4 minute, 30", -270), ("Four minutes, 15 seconds", -255),
        ("We're now hitting the 4 minute mark", -241), ("Three minutes, 45 seconds", -225),
        ("Three minutes, 25 seconds", -205), ("Firing command coming in now", -187), ("T-3 minutes and counting", -180),
        ("T-2 minutes, 45 seconds", -165), ("The members of the launch team here", -161), ("T-1 minute, 35 seconds", -95), ("One minute, 25 seconds", -85),
        ("Eighty second mark", -80), ("leading up to the ignition", -66), ("T-60 seconds and counting", -60), ("55 seconds and counting", -55),
        ("We have passed the 50-second mark", -50), ("40 seconds away", -40), ("35 seconds and counting", -35),
        ("30 seconds and counting", -30), ("T-25 seconds", -25), ("20 seconds and counting", -20), ("T-15 seconds", -15),
        ("12, 11, 10, 9", -12), ("6, 5, 4, 3, 2, 1, zero", -6), ("LIFTOFF. We have", 1), ("Tower cleared", 12),
        ("Neil Armstrong reporting their roll", 18), ("One BRAVO is an abort", 47), ("Down range 1 mile", 67),
        ("Two minutes, 32 seconds", -152), ("Two minutes, 10 seconds", -130), ("Just passed the 2 minute", -119),
        ("T-1 minute, 54", -114), ("At 3 minutes, downrange", 181), ("Booster says it is looking good at 5", 301),
        ("Apollo 11 is still right down the ground track", 461)]


def pao(calls: list[Call]) -> list[Call]:
    """Public Affairs' own words, timed, and the voices of the recovery that TEC leaves out."""
    lines = parse_pao((SRC / "a11transcript_pao.html").read_text(encoding="latin1"))
    tape_times(lines)
    pairs = match(lines, calls)
    at: list[float | None] = [None] * len(lines)
    for i, k in pairs.items():
        at[i] = calls[k].t
    low = -6000.0
    for i, x in enumerate(lines):             # times the announcer says himself
        if at[i] is not None:
            low = at[i]
            continue
        if x.who != "PAO":
            continue
        t = None
        m = SAYS.search(x.text[:140])
        if m:
            t = int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3] or 0)
        elif x.get is not None and x.get < 0:
            m = next((k for k in MINUS.finditer(x.text[:190]) if k.start() < 130 and (k[1] or k[2] or k[3])), None)
            if m:
                t = -(int((m[1] or "0").replace("one", "1")) * 3600 + int(m[2] or 0) * 60 + int(m[3] or 0))
        nxt = next((at[j] for j in range(i + 1, min(i + 400, len(lines))) if j in pairs), None)
        if t is not None and t >= low - 90 and (nxt is None or t <= nxt + 900) and \
                (x.get is None or abs(t - x.get) < 3 * 3600):
            at[i] = max(t, low)
            low = at[i]
    return spread(lines, at, calls)


def spread(lines, at, calls) -> list[Call]:
    """Times for the lines without one: after what came before them, at speaking pace, squeezed into the gap there is."""
    n, out = len(lines), []
    i = 0
    clock = -5460.0
    while i < n:
        if at[i] is not None:
            clock = max(clock, at[i])
            out.append((i, clock, True))
            clock += len(lines[i].text) / PACE
            i += 1
            continue
        j = i + 1
        while j < n and at[j] is None and lines[j].tape == lines[i].tape:
            j += 1
        need = sum(len(x.text) for x in lines[i:j]) / PACE
        start = clock
        tape = lines[i].get
        ahead = next((at[k] for k in range(j, n) if at[k] is not None), 1e9)
        if tape is not None and tape > start and ahead > tape and (i == 0 or lines[i - 1].tape != lines[i].tape):
            start = tape                       # a new tape began later than the last line ended
        room = at[j] - start if j < n and at[j] is not None else \
            lines[j].get - start if j < n and lines[j].get is not None and lines[j].get > start else ahead - start
        pace = min(1.0, max(room, 1) / need) if need else 1
        for k in range(i, j):
            out.append((k, start, False))
            start += len(lines[k].text) / PACE * pace
        clock = start
        i = j
    res = []
    end = calls[-1].t
    for k, t, sure in out:
        x = lines[k]
        if x.who == "PAO" or (t > end - 600 and x.who not in ("SC", "CAPCOM", "") and not known(x, calls)):
            if re.match(r"\(?(all )?dead air|no comments", x.text, re.I):
                continue
            res.append(Call(round(t), x.who, x.text, sure=sure))
    return once(cue(once(res)))


def once(calls: list[Call]) -> list[Call]:
    """Some tape pages were typed twice ("REVISED"): the later typing is kept."""
    out: list[Call] = []
    for c in calls:
        a = set(words(c.text))
        if out and out[-1].who == c.who and abs(out[-1].t - c.t) < 5 and len(c.text) > 40 and out[-1].text[:35] == c.text[:35]:
            out.pop()                         # the end of one tape and the start of the next
        for k in range(len(out) - 1, max(-1, len(out) - 6), -1):
            b = set(words(out[k].text))
            if out[k].who == c.who and len(a) > 8 and len(a & b) > 0.75 * min(len(a), len(b)) and len(b) > 8 \
                    and len(a & b) > 0.6 * max(len(a), len(b)):
                c.t, c.sure = out[k].t, out[k].sure
                del out[k]
                break
        out.append(c)
    return out


def known(x: Line, calls: list[Call]) -> bool:
    b = set(words(x.text))
    return any(len(b & set(words(c.text))) >= 0.6 * len(b) for c in calls[-160:])


def cue(calls: list[Call]) -> list[Call]:
    """Splits the launch commentary at the phrases whose second is known."""
    out = []
    for c in calls:
        if not -400 < c.t < 480:
            out.append(c)
            continue
        cuts = []
        for p, t in CUES:                     # "5 minutes, 20 seconds and counting" isn't the last 20 seconds
            m = re.search(r"(?<!minutes, )(?<!minute, )" + re.escape(p), c.text)
            if m:
                cuts.append((m.start(), t))
        cuts.sort()
        if not cuts:
            out.append(c)
            continue
        if cuts[0][0] > 0:
            cuts.insert(0, (0, min(c.t, cuts[0][1] - round(cuts[0][0] / PACE))))
        for (a, t), (b, _) in zip(cuts, cuts[1:] + [(len(c.text), 0)]):
            out.append(Call(t, c.who, c.text[a:b].strip(), sure=True))
    return sorted(out, key=lambda c: c.t)
