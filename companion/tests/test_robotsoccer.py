"""Archived RoboCup positions, packet boundaries, and unavailable-archive playback."""

import asyncio
import gzip
import os
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, patch

import httpx

from sensecap import robotsoccer as soccer


class RobotSoccerReplay(unittest.TestCase):
    def test_championship_preserves_players_clock_goal_and_final_whistle(self):
        data = soccer.read_bundle()
        size = soccer.SAMPLE
        rows = [data[i : i + size] for i in range(0, len(data), size)]
        self.assertEqual(len(rows), 3115)
        row = next(r for r in rows if int.from_bytes(r[:2], "little") == 101)
        # The official cycle-101 ball is (4.2015, 18.1254) metres and
        # the HELIOS keeper is at (-37.368, 1.0163).
        self.assertEqual(tuple(row[5:9]), (121, 111, 38, 77))
        self.assertNotIn(255, row[5:])
        scoring = next(i for i, r in enumerate(rows) if r[2])
        self.assertEqual(scoring, 1816)
        self.assertEqual(rows[scoring][:5], bytes((186, 13, 1, 0, 41)))
        self.assertEqual(rows[scoring - 1][2:4], b"\0\0")
        self.assertEqual(sum(1 for r in rows if r[:2] == rows[scoring][:2]), 26)
        self.assertEqual(rows[-1][:5], bytes((112, 23, 1, 0, 10)))

    def test_empty_cache_and_offline_archive_send_complete_championship(self):
        screen = SimpleNamespace(service=object(), start=AsyncMock(), send=AsyncMock(return_value=True))
        unavailable = AsyncMock(side_effect=httpx.ConnectError("offline"))
        sleep = asyncio.sleep

        async def yield_to_loader(_delay):
            await sleep(0)

        with (
            tempfile.TemporaryDirectory() as cache,
            patch.object(soccer, "LOGS", Path(cache)),
            patch.object(soccer, "Screen", return_value=screen),
            patch.object(soccer, "download", unavailable),
            patch.object(soccer.asyncio, "sleep", yield_to_loader),
            self.assertLogs(soccer.log, "WARNING"),
        ):
            asyncio.run(
                asyncio.wait_for(soccer.run(SimpleNamespace(print=False, once=True, host="unused")), 5)
            )
        messages = [call.args[0] for call in screen.send.await_args_list]
        self.assertEqual(messages[0], "B\t0\tHELIOS2023\tCYRUS\tFINAL\t3115")
        self.assertEqual(messages[-1], "E\t0")
        self.assertEqual(unavailable.await_count, 2)
        data = bytearray()
        for packet in messages[1:-1]:
            kind, index, offset, encoded = packet.split("\t")
            self.assertEqual((kind, index, int(offset)), ("D", "0", len(data) // soccer.SAMPLE))
            self.assertLessEqual(len(packet), 4200)
            data.extend(bytes.fromhex(encoded))
        self.assertEqual(data, soccer.read_bundle())

    def test_bad_cache_is_replaced_and_verified_on_next_load(self):
        data = soccer.read_bundle()
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            path = cache / (soccer.MATCHES[0].name + ".replay")
            path.write_bytes(b"corrupt")
            with (
                patch.object(soccer, "read_bundle", side_effect=ValueError("damaged")),
                patch.object(soccer, "download", AsyncMock(return_value=data)) as fetch,
                self.assertLogs(soccer.log, "WARNING"),
            ):
                self.assertEqual(asyncio.run(soccer.load_match(None, 0, cache)), data)
                self.assertEqual(asyncio.run(soccer.load_match(None, 0, cache)), data)
                self.assertEqual(fetch.await_count, 1)
            self.assertEqual(path.read_bytes(), data)

    @unittest.skipUnless(os.environ.get("ROBOCUP_TEST_ARCHIVE"), "optional original .rcg.gz fixtures")
    def test_original_competition_logs(self):
        archive = Path(os.environ["ROBOCUP_TEST_ARCHIVE"])
        for match, expected in zip(soccer.MATCHES, [(3115, 1, 0), (3225, 3, 0), (3190, 1, 3)]):
            with self.subTest(match=match.name):
                with gzip.open(archive / (match.name + ".rcg.gz"), "rb") as f:
                    packed = soccer.convert(f.read(), match)
                self.assertTrue(soccer.valid_packed(packed, match))
                self.assertEqual(
                    (len(packed) // soccer.SAMPLE, *packed[-soccer.SAMPLE + 2 : -soccer.SAMPLE + 4]),
                    expected,
                )
