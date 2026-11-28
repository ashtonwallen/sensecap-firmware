"""Feeds the Chess firmware: Lichess TV live games, historical games when offline or on the Classics channel.

Lichess TV is public (no account). One stream at a time, a plain User-Agent, a minute's pause after a 429,
and no streaming while the screen is away.
Run: uv run python -m sensecap.chess [--host sensecap-chess.local] [--print] [--channel blitz]
"""
import argparse
import asyncio
import io
import json
import logging
import random
import time

import chess
import chess.pgn
import httpx

from .common import Screen, clean, setup_logging

log = logging.getLogger("sensecap.chess")
LICHESS = "https://lichess.org"
USER_AGENT = "sensecap-chess/0.1 (desk display)"
CHANNELS = {"best": "Top rated", "bullet": "Bullet", "blitz": "Blitz", "rapid": "Rapid", "classical": "Classical",
            "chess960": "Chess960", "bot": "Bot", "classics": "Classics"}
CLASSIC_MOVE_S = 5.0
CLASSIC_END_S = 15.0
RESULT_HOLD_S = 8.0

# Historical games: white, black, event, name, movetext (checked by python-chess at load time).
CLASSICS = [
    ("Paul Morphy", "Duke Karl / Count Isouard", "Paris 1858", "Opera Game",
     "1.e4 e5 2.Nf3 d6 3.d4 Bg4 4.dxe5 Bxf3 5.Qxf3 dxe5 6.Bc4 Nf6 7.Qb3 Qe7 8.Nc3 c6 9.Bg5 b5 10.Nxb5 cxb5 "
     "11.Bxb5+ Nbd7 12.O-O-O Rd8 13.Rxd7 Rxd7 14.Rd1 Qe6 15.Bxd7+ Nxd7 16.Qb8+ Nxb8 17.Rd8# 1-0"),
    ("Adolf Anderssen", "Lionel Kieseritzky", "London 1851", "Immortal Game",
     "1.e4 e5 2.f4 exf4 3.Bc4 Qh4+ 4.Kf1 b5 5.Bxb5 Nf6 6.Nf3 Qh6 7.d3 Nh5 8.Nh4 Qg5 9.Nf5 c6 10.g4 Nf6 "
     "11.Rg1 cxb5 12.h4 Qg6 13.h5 Qg5 14.Qf3 Ng8 15.Bxf4 Qf6 16.Nc3 Bc5 17.Nd5 Qxb2 18.Bd6 Bxg1 19.e5 Qxa1+ "
     "20.Ke2 Na6 21.Nxg7+ Kd8 22.Qf6+ Nxf6 23.Be7# 1-0"),
    ("Adolf Anderssen", "Jean Dufresne", "Berlin 1852", "Evergreen Game",
     "1.e4 e5 2.Nf3 Nc6 3.Bc4 Bc5 4.b4 Bxb4 5.c3 Ba5 6.d4 exd4 7.O-O d3 8.Qb3 Qf6 9.e5 Qg6 10.Re1 Nge7 "
     "11.Ba3 b5 12.Qxb5 Rb8 13.Qa4 Bb6 14.Nbd2 Bb7 15.Ne4 Qf5 16.Bxd3 Qh5 17.Nf6+ gxf6 18.exf6 Rg8 "
     "19.Rad1 Qxf3 20.Rxe7+ Nxe7 21.Qxd7+ Kxd7 22.Bf5+ Ke8 23.Bd7+ Kf8 24.Bxe7# 1-0"),
    ("Donald Byrne", "Bobby Fischer", "New York 1956", "Game of the Century",
     "1.Nf3 Nf6 2.c4 g6 3.Nc3 Bg7 4.d4 O-O 5.Bf4 d5 6.Qb3 dxc4 7.Qxc4 c6 8.e4 Nbd7 9.Rd1 Nb6 10.Qc5 Bg4 "
     "11.Bg5 Na4 12.Qa3 Nxc3 13.bxc3 Nxe4 14.Bxe7 Qb6 15.Bc4 Nxc3 16.Bc5 Rfe8+ 17.Kf1 Be6 18.Bxb6 Bxc4+ "
     "19.Kg1 Ne2+ 20.Kf1 Nxd4+ 21.Kg1 Ne2+ 22.Kf1 Nc3+ 23.Kg1 axb6 24.Qb4 Ra4 25.Qxb6 Nxd1 26.h3 Rxa2 "
     "27.Kh2 Nxf2 28.Re1 Rxe1 29.Qd8+ Bf8 30.Nxe1 Bd5 31.Nf3 Ne4 32.Qb8 b5 33.h4 h5 34.Ne5 Kg7 35.Kg1 Bc5+ "
     "36.Kf1 Ng3+ 37.Ke1 Bb4+ 38.Kd1 Bb3+ 39.Kc1 Ne2+ 40.Kb1 Nc3+ 41.Kc1 Rc2# 0-1"),
    ("Garry Kasparov", "Veselin Topalov", "Wijk aan Zee 1999", "Kasparov's Immortal",
     "1.e4 d6 2.d4 Nf6 3.Nc3 g6 4.Be3 Bg7 5.Qd2 c6 6.f3 b5 7.Nge2 Nbd7 8.Bh6 Bxh6 9.Qxh6 Bb7 10.a3 e5 "
     "11.O-O-O Qe7 12.Kb1 a6 13.Nc1 O-O-O 14.Nb3 exd4 15.Rxd4 c5 16.Rd1 Nb6 17.g3 Kb8 18.Na5 Ba8 19.Bh3 d5 "
     "20.Qf4+ Ka7 21.Rhe1 d4 22.Nd5 Nbxd5 23.exd5 Qd6 24.Rxd4 cxd4 25.Re7+ Kb6 26.Qxd4+ Kxa5 27.b4+ Ka4 "
     "28.Qc3 Qxd5 29.Ra7 Bb7 30.Rxb7 Qc4 31.Qxf6 Kxa3 32.Qxa6+ Kxb4 33.c3+ Kxc3 34.Qa1+ Kd2 35.Qb2+ Kd1 "
     "36.Bf1 Rd2 37.Rd7 Rxd7 38.Bxc4 bxc4 39.Qxh8 Rd3 40.Qa8 c3 41.Qa4+ Ke1 42.f4 f5 43.Kc1 Rd2 44.Qa7 1-0"),
    ("Deep Blue", "Garry Kasparov", "New York 1997", "Deep Blue, game 6",
     "1.e4 c6 2.d4 d5 3.Nc3 dxe4 4.Nxe4 Nd7 5.Ng5 Ngf6 6.Bd3 e6 7.N1f3 h6 8.Nxe6 Qe7 9.O-O fxe6 10.Bg6+ Kd8 "
     "11.Bf4 b5 12.a4 Bb7 13.Re1 Nd5 14.Bg3 Kc8 15.axb5 cxb5 16.Qd3 Bc6 17.Bf5 exf5 18.Rxe7 Bxe7 19.c4 1-0"),
    ("Richard Reti", "Savielly Tartakower", "Vienna 1910", "Reti's Mate",
     "1.e4 c6 2.d4 d5 3.Nc3 dxe4 4.Nxe4 Nf6 5.Qd3 e5 6.dxe5 Qa5+ 7.Bd2 Qxe5 8.O-O-O Nxe4 9.Qd8+ Kxd8 "
     "10.Bg5+ Kc7 11.Bd8# 1-0"),
    ("Stepan Levitsky", "Frank Marshall", "Breslau 1912", "Gold Coins Game",
     "1.d4 e6 2.e4 d5 3.Nc3 c5 4.Nf3 Nc6 5.exd5 exd5 6.Be2 Nf6 7.O-O Be7 8.Bg5 O-O 9.dxc5 Be6 10.Nd4 Bxc5 "
     "11.Nxe6 fxe6 12.Bg4 Qd6 13.Bh3 Rae8 14.Qd2 Bb4 15.Bxf6 Rxf6 16.Rad1 Qc5 17.Qe2 Bxc3 18.bxc3 Qxc3 "
     "19.Rxd5 Nd4 20.Qh5 Ref8 21.Re5 Rh6 22.Qg5 Rxh3 23.Rc5 Qg3 0-1"),
]

STATUS_TEXT = {"mate": "Checkmate", "resign": "Resignation", "outoftime": "Time out", "timeout": "Left the game",
               "stalemate": "Stalemate", "draw": "Draw agreed", "aborted": "Aborted", "noStart": "No start",
               "cheat": "Cheat detected", "variantEnd": "Variant end", "insufficientMaterialClaim": "Insufficient material"}


def load_classics() -> list[dict]:
    games = []
    for white, black, event, name, movetext in CLASSICS:
        game = chess.pgn.read_game(io.StringIO(movetext))
        if game is None or game.errors:
            log.warning("classic %s does not parse: %s", name, game.errors if game else "empty")
            continue
        moves = list(game.mainline_moves())
        games.append({"white": white, "black": black, "event": event, "name": name, "moves": moves,
                      "result": movetext.split()[-1]})
    return games


class State:
    """Everything the screen shows; text() is the full set of lines for set_chess."""

    def __init__(self):
        self.label = ("best", "Top rated", "Lichess TV")
        self.players = ("", "", "", "", "", "")
        self.flip = False
        self.pos = ("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR", "-", "", "-")
        self.clock: tuple[float, float] | None = None
        self.clock_at = time.monotonic()
        self.turn = "w"
        self.running = False
        self.result = ("", "")
        self.note = ""
        self.changed = asyncio.Event()

    def touch(self):
        self.changed.set()

    def clock_now(self) -> tuple[str, str]:
        if not self.clock:
            return "-", "-"
        w, b = self.clock
        if self.running and not self.result[0]:
            spent = time.monotonic() - self.clock_at
            if self.turn == "w":
                w = max(0.0, w - spent)
            else:
                b = max(0.0, b - spent)
        return f"{w:.1f}", f"{b:.1f}"

    def text(self) -> str:
        w, b = self.clock_now()
        lines = [
            "\t".join(["label", *self.label]),
            "\t".join(["players", *self.players]),
            f"flip\t{int(self.flip)}",
            "\t".join(["pos", *self.pos]),
            f"clock\t{w}\t{b}\t{self.turn}\t{int(self.running)}",
            "\t".join(["result", *self.result]),
        ]
        if self.note:
            lines.append(f"note\t{self.note}")
        return "\n".join(lines)


def check_square(board: chess.Board) -> str:
    if board.is_check():
        k = board.king(board.turn)
        if k is not None:
            return chess.square_name(k)
    return "-"


def move_label(before: chess.Board, move: chess.Move) -> str:
    try:
        san = before.san(move)
    except Exception:
        san = move.uci()[:2] + "-" + move.uci()[2:]
    n = before.fullmove_number
    return f"{n}. {san}" if before.turn == chess.WHITE else f"{n}... {san}"


def end_of_board(board: chess.Board) -> tuple[str, str] | None:
    if board.is_checkmate():
        return ("1-0" if board.turn == chess.BLACK else "0-1"), "Checkmate"
    if board.is_stalemate():
        return "1/2-1/2", "Stalemate"
    return None


class ChessScreen(Screen):
    """Screen that also follows the firmware's Channel text sensor."""

    def __init__(self, host: str, on_channel):
        super().__init__(host, "set_chess", "sensecap-chess")
        self.on_channel = on_channel
        self.channel_key = None

    async def _connected(self):
        from aioesphomeapi import TextSensorInfo, TextSensorState
        entities, services = await self.client.list_entities_services()
        self.service = next((s for s in services if s.name == self.action), None)
        self.channel_key = next((e.key for e in entities
                                 if isinstance(e, TextSensorInfo) and e.object_id == "channel"), None)

        def on_state(st):
            if isinstance(st, TextSensorState) and st.key == self.channel_key and not st.missing_state:
                self.on_channel(st.state)

        self.client.subscribe_states(on_state)
        log.info("connected to screen%s", "" if self.service else " (no set_chess action: other firmware?)")
        self.connected.set()


class Feeder:
    def __init__(self, args):
        self.args = args
        self.state = State()
        self.channel = args.channel if args.channel in CHANNELS else "best"
        self.channel_changed = asyncio.Event()
        self.classics = load_classics()
        self.classic_i = random.randrange(len(self.classics)) if self.classics else 0
        self.classic_ply = 0
        self.screen = None if args.print else ChessScreen(args.host, self.set_channel)

    def set_channel(self, key: str):
        key = key if key in CHANNELS else "best"
        if key != self.channel:
            log.info("channel %s", key)
            self.channel = key
            self.channel_changed.set()

    # ---- sending ----------------------------------------------------------------------------
    async def sender(self):
        last, last_sent = None, 0.0
        while True:
            try:
                await asyncio.wait_for(self.state.changed.wait(), 30)
            except asyncio.TimeoutError:
                pass
            self.state.changed.clear()
            await asyncio.sleep(0.05)  # gather a burst into one update
            text = self.state.text()
            if self.screen:
                if text != last or time.time() - last_sent > 30:
                    if await self.screen.send(text):
                        last, last_sent = text, time.time()
            elif text != last:
                print("----", time.strftime("%H:%M:%S"))
                print(text, flush=True)
                last = text

    async def until_channel_change(self, seconds: float) -> bool:
        """Sleep; True if the channel changed meanwhile."""
        try:
            await asyncio.wait_for(self.channel_changed.wait(), seconds)
            return True
        except asyncio.TimeoutError:
            return False

    # ---- historical games -------------------------------------------------------------------
    async def classics_for(self, seconds: float | None, note: str = ""):
        """Replay historical games until the channel changes (or `seconds` pass)."""
        if not self.classics:
            self.state.note = note or "No historical games"
            self.state.touch()
            await self.until_channel_change(seconds or 3600)
            return
        deadline = None if seconds is None else time.monotonic() + seconds
        while True:
            g = self.classics[self.classic_i % len(self.classics)]
            board = chess.Board()
            for m in g["moves"][: self.classic_ply]:
                board.push(m)
            s = self.state
            s.label = ("classics", "Classics", f"{g['name']}, {g['event']}")
            s.players = (clean(g["white"], 22), "", "", clean(g["black"], 22), "", "")
            s.flip = False
            s.clock, s.running, s.note = None, False, note
            if self.classic_ply >= len(g["moves"]):
                end = end_of_board(board)
                if end:
                    s.result = end
                else:
                    loser = "Black" if g["result"] == "1-0" else "White"
                    s.result = (g["result"], f"{loser} resigned" if g["result"] != "1/2-1/2" else "Draw")
                wait = CLASSIC_END_S
            else:
                s.result = ("", "")
                wait = CLASSIC_MOVE_S if self.classic_ply else 2.0
            last = board.peek() if board.move_stack else None
            label = ""
            if last:
                before = board.copy()
                before.pop()
                label = move_label(before, last)
            s.pos = (board.board_fen(), last.uci() if last else "-", label, check_square(board))
            s.turn = "w" if board.turn == chess.WHITE else "b"
            s.touch()
            if deadline is not None:
                wait = min(wait, max(0.0, deadline - time.monotonic()))
            if await self.until_channel_change(wait):
                return
            if self.classic_ply >= len(g["moves"]):
                self.classic_i += 1
                self.classic_ply = 0
            else:
                self.classic_ply += 1
            if deadline is not None and time.monotonic() >= deadline:
                return

    # ---- Lichess TV --------------------------------------------------------------------------
    def setup_game(self, d: dict, channel: str):
        s = self.state
        players = {p.get("color"): p for p in d.get("players") or []}
        row, secs = [], []
        for color in ("white", "black"):
            p = players.get(color) or {}
            u = p.get("user") or {}
            name = u.get("name") or (f"Stockfish level {p['ai']}" if p.get("ai") else "Anonymous")
            row += [clean(name, 20), clean(u.get("title") or "", 4), str(p.get("rating") or "")]
            secs.append(float(p.get("seconds") or 0))
        s.players = tuple(row)
        s.flip = d.get("orientation") == "black"
        s.label = (channel, CHANNELS[channel], "Lichess TV")
        board = chess.Board(d.get("fen") or chess.STARTING_FEN, chess960=channel == "chess960")
        s.pos = (board.board_fen(), "-", "", check_square(board))
        s.clock = (secs[0], secs[1]) if any(secs) else None
        s.clock_at = time.monotonic()
        s.turn = "w" if board.turn == chess.WHITE else "b"
        s.running = board.fullmove_number > 1
        s.result = end_of_board(board) or ("", "")
        s.note = ""
        s.touch()
        return board

    def apply_fen(self, board: chess.Board, d: dict, channel: str) -> chess.Board:
        s = self.state
        try:
            after = chess.Board(d["fen"], chess960=channel == "chess960")
        except (KeyError, ValueError):
            return board
        lm = d.get("lm") or ""
        label = ""
        if lm:
            try:
                mv = chess.Move.from_uci(lm)
                label = move_label(board, mv)
                if board.is_castling(mv):
                    # Lichess may give castling as king-takes-rook; the screen draws the king's own move.
                    file = 6 if board.is_kingside_castling(mv) else 2
                    lm = chess.square_name(mv.from_square) + chess.square_name(
                        chess.square(file, chess.square_rank(mv.from_square)))
            except ValueError:
                label = lm
        s.pos = (after.board_fen(), lm[:4] or "-", label, check_square(after))
        if d.get("wc") is not None and d.get("bc") is not None:
            s.clock = (float(d["wc"]), float(d["bc"]))
            s.clock_at = time.monotonic()
        s.turn = "w" if after.turn == chess.WHITE else "b"
        s.running = after.fullmove_number > 1 or after.turn == chess.BLACK
        end = end_of_board(after)
        if end:
            s.result = end
        s.touch()
        return after

    async def game_result(self, http: httpx.AsyncClient, game_id: str) -> tuple[str, str] | None:
        r = await http.get(f"{LICHESS}/game/export/{game_id}", params={"moves": "false", "clocks": "false",
                           "evals": "false", "opening": "false"}, headers={"Accept": "application/json"})
        if r.status_code == 429:
            raise RateLimited()
        if r.status_code != 200:
            return None
        g = r.json()
        status, winner = g.get("status") or "", g.get("winner")
        if status in ("created", "started"):
            return None
        score = "1-0" if winner == "white" else "0-1" if winner == "black" else "1/2-1/2"
        if status in ("aborted", "noStart"):
            score = "*"
        reason = STATUS_TEXT.get(status, status.capitalize())
        if winner and status in ("resign", "outoftime", "timeout"):
            loser = "Black" if winner == "white" else "White"
            reason = {"resign": f"{loser} resigned", "outoftime": f"{loser} ran out of time",
                      "timeout": f"{loser} left"}[status]
        return score, reason

    async def screen_gone(self):
        while self.screen is None or self.screen.connected.is_set():
            await asyncio.sleep(5)

    async def stream(self, http: httpx.AsyncClient, channel: str) -> str | None:
        """Follow one channel's featured game. Returns the id of a game that just ended (None: stream closed)."""
        url = f"{LICHESS}/api/tv/feed" if channel == "best" else f"{LICHESS}/api/tv/{channel}/feed"
        game_id, board = None, None
        async with http.stream("GET", url, timeout=httpx.Timeout(15, read=None)) as r:
            if r.status_code == 429:
                raise RateLimited()
            r.raise_for_status()
            log.info("streaming %s", channel)
            async for line in r.aiter_lines():
                if not line.strip():
                    continue
                try:
                    msg = json.loads(line)
                except ValueError:
                    continue
                t, d = msg.get("t"), msg.get("d") or {}
                if t == "featured":
                    if game_id and d.get("id") != game_id:
                        return game_id  # a new game: the previous one is over
                    game_id = d.get("id")
                    board = self.setup_game(d, channel)
                elif t == "fen" and board is not None:
                    board = self.apply_fen(board, d, channel)
        return None

    async def live(self, http: httpx.AsyncClient, channel: str):
        """Lichess TV until the channel changes. Falls back to historical games when Lichess can't be reached."""
        while channel == self.channel:
            self.channel_changed.clear()
            task = asyncio.ensure_future(self.stream(http, channel))
            change = asyncio.ensure_future(self.channel_changed.wait())
            gone = asyncio.ensure_future(self.screen_gone())
            done, _ = await asyncio.wait([task, change, gone], return_when=asyncio.FIRST_COMPLETED)
            change.cancel()
            gone.cancel()
            if task not in done:
                task.cancel()
                try:
                    await task
                except BaseException:
                    pass
                return
            try:
                ended = task.result()
            except RateLimited:
                log.info("lichess asked us to slow down; waiting a minute")
                await self.classics_for(65, "Lichess busy, back soon")
                continue
            except Exception as exc:
                log.info("lichess unreachable: %s", exc)
                await self.classics_for(60, "Lichess unreachable")
                continue
            if ended:
                try:
                    res = await self.game_result(http, ended)
                except RateLimited:
                    res = None
                    await asyncio.sleep(60)
                except Exception as exc:
                    log.info("result lookup failed: %s", exc)
                    res = None
                if res:
                    self.state.result = res
                    self.state.running = False
                    self.state.touch()
                    log.info("game %s ended %s %s", ended, *res)
                if await self.until_channel_change(RESULT_HOLD_S):
                    return
            else:
                await asyncio.sleep(2)  # the stream closed by itself; reopen

    async def run(self):
        sender = asyncio.ensure_future(self.sender())  # noqa: F841
        if self.screen:
            await self.screen.start()
        headers = {"User-Agent": USER_AGENT}
        async with httpx.AsyncClient(headers=headers, timeout=20, follow_redirects=True) as http:
            while True:
                if self.screen and not self.screen.connected.is_set():
                    await self.screen.connected.wait()  # no streaming while nobody is watching
                    await asyncio.sleep(1)  # the Channel state arrives right after connecting
                self.channel_changed.clear()
                channel = self.channel
                if channel == "classics":
                    await self.classics_for(None)
                else:
                    await self.live(http, channel)
                if self.screen and not self.screen.connected.is_set():
                    log.info("screen away; pausing")


class RateLimited(Exception):
    pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="sensecap-chess.local")
    ap.add_argument("--print", action="store_true", help="print what would be sent instead of sending")
    ap.add_argument("--channel", default="best", choices=list(CHANNELS), help="channel when there is no screen")
    args = ap.parse_args()
    setup_logging("chess", console=not args.print)
    try:
        async def go():  # the screen client needs a running loop when it is created
            await Feeder(args).run()

        asyncio.run(go())
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
