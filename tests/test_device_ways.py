"""Which ways up tests/device_test.py turns a glass: run with python3 -m unittest discover -s tests."""

import contextlib
import io
import unittest

from device_test import Run, turn_glass, turns_for


class StillScreen:
    """A Skyscope whose board turns no picture: it keeps the rotation set, and its status goes on saying 0."""

    def __init__(self):
        self.settings = {"rotation": 0}
        self.restarting = False

    def json(self, path, body=None, timeout=10):
        if path == "/api/settings" and body is not None:
            self.restarting = body["rotation"] != self.settings["rotation"]
            self.settings = dict(body)
        return 200, dict(self.settings) if path == "/api/settings" else {"rotation": 0}

    def up(self):
        down, self.restarting = self.restarting, False
        return not down


class Ways(unittest.TestCase):
    def test_a_panel_standing_up(self):
        self.assertEqual(turns_for("800x1280", "own"), [("portrait", 0)])
        self.assertEqual(turns_for("800x1280", "portrait"), [("portrait", 0)])
        self.assertEqual(turns_for("800x1280", "landscape"), [("landscape", 90)])
        self.assertEqual(turns_for("800x1280", "both"), [("portrait", 0), ("landscape", 90)])

    def test_a_panel_lying_down(self):
        self.assertEqual(turns_for("640x480", "own"), [("landscape", 0)])
        self.assertEqual(turns_for("640x480", "portrait"), [("portrait", 90)])
        self.assertEqual(turns_for("640x480", "both"), [("landscape", 0), ("portrait", 90)])

    def test_a_square_glass_has_one_way(self):
        for way in ("own", "portrait", "landscape", "both"):
            self.assertEqual(turns_for("720x720", way), [("square", 0)])

    def test_a_board_that_does_not_turn(self):
        # Left out of "both" without a failure; a failure where that way alone was asked for.
        for only in (False, True):
            run, said = Run(), io.StringIO()
            with contextlib.redirect_stdout(said):
                got = turn_glass(StillScreen(), run, {"rotation": 90}, "landscape", only)
            self.assertEqual((got, run.failed), ({}, 1 if only else 0))
            self.assertIn("turns no picture", said.getvalue())


if __name__ == "__main__":
    unittest.main()
