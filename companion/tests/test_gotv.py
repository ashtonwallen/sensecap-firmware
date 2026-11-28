"""Check the spectator's reconstructed nine-line position against OGS snapshots."""

import hashlib
import json
import unittest
from sensecap import gotv


class GoTV(unittest.TestCase):
    def test_archived_boards_match_ogs(self):
        # SHA-256 prefixes of the 81-point boards from the public games/{id}/state endpoint.
        expected = {
            92896837: "02ad934c2dc9afe1",
            92896623: "327fc9b9ef3e2627",
            92890714: "32b34c66fe079305",
            92896936: "ad06e32b3001eb48",
        }
        games = json.loads(gotv.ARCHIVE.read_text(encoding="utf-8"))
        self.assertEqual(set(expected), {g["id"] for g in games})
        for g in games:
            with self.subTest(game=g["id"]):
                positions = list(gotv.positions(g["moves"]))
                self.assertEqual(len(positions), len(g["moves"]) + 1)
                board = positions[-1][0]
                self.assertEqual(hashlib.sha256(board.encode()).hexdigest()[:16], expected[g["id"]])
                line = gotv.message(g, "REPLAY", len(g["moves"]), positions[-1], final=True).split("\t")
                self.assertEqual(len(line), 16)
                self.assertEqual(line[10], board)
                self.assertIn(g["winner"], line[13])
                early = gotv.message(g, "REPLAY", 0, positions[0]).split("\t")
                self.assertEqual(early[13], "")

    def test_capture_pass_and_illegal_duplicate(self):
        states = list(gotv.positions([(1, 0), (0, 0), (0, 1), (-1, -1)]))
        board, last, black, white, recent = states[-1]
        self.assertEqual((board[0], last, black, white), (".", -1, 1, 0))
        self.assertTrue(recent.endswith("PASS"))
        with self.assertRaises(ValueError):
            list(gotv.positions([(4, 4), (4, 4)]))
