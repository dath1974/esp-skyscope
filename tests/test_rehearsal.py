"""tools/rehearsal.py without a Skyscope: the flights where they should be at each moment, the calendar around them,
what this machine answers, and every scene played on a stand-in that follows a calendar as the Skyscope does."""

import json
import queue
import re
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import rehearsal  # noqa: E402

BMP = b"BM" + bytes(8) + (70).to_bytes(4, "little") + bytes(4) + (1).to_bytes(4, "little") + \
    (-1).to_bytes(4, "little", signed=True) + bytes(44) + bytes(4)


def unix(stamp):
    return int(time.mktime(time.strptime(stamp, "%Y%m%dT%H%M%SZ")) - time.timezone)


class Clock:
    """Time that goes only when somebody waits."""

    def __init__(self):
        self.now = 1_800_000_000.0

    def time(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds

    def wait_for(self, condition, seconds, every=2):
        end = self.now + seconds
        while self.now < end:
            value = condition()
            if value:
                return value
            self.sleep(every)
        return None


class FakeSkyscope:
    """What of a Skyscope the rehearsal leans on: settings, the calendar read at a new airline (worker.cpp), the leg due
    begun (calendar.h next_step), the aircraft found and lost (follow.h), and the last flight's times (trip.h)."""

    def __init__(self, stage, clock, new_firmware=True):
        self.stage, self.clock, self.new_firmware = stage, clock, new_firmware
        self.kept = {"follow": "", "calendar_last": 0, "calendar_airline": "", "calendar_lead_min": 30, "theme": "dark"}
        self.legs, self.trip, self.seen, self.heard = [], {}, None, 0
        self.diverted, self.read_for = "http://here", None

    def up(self):
        return True

    def lookup(self):
        """The aircraft followed, as the Skyscope asks an exchange for it."""
        id_ = {"UA1234": "UAL1234"}.get(self.kept["follow"], self.kept["follow"])
        status, _, body, _ = self.stage.answer(f"/api.adsb.lol/v2/callsign/{id_}", {})
        assert status == 200
        return next(iter(json.loads(body)["ac"]), None)

    def tick(self):
        k, now = self.kept, self.clock.now
        if self.read_for != k["calendar_airline"]:
            self.read_for = k["calendar_airline"]
            _, kind, body, _ = self.stage.answer("/calendar.example/secret", {"Accept": "text/calendar"})
            assert kind == "text/calendar"
            named = lambda title: (re.search(r"\[(.+)\]", title) or re.match(r"(\w+ \d+)", title)).group(1)
            self.legs = [{"flight": named(t).replace(" ", ""), "departs": unix(a), "arrives": unix(b)}
                         for a, b, t in re.findall(r"DTSTART:(\S+)\r\nDTEND:(\S+)\r\nSUMMARY:(UA [^\r]+)",
                                                   body.decode())]
        if not k["follow"]:
            if self.trip.get("end") == "flying":
                self.trip.update({"end": "stopped", "box": False})
            for leg in self.legs:
                if leg["departs"] > k["calendar_last"] and \
                        leg["departs"] - k["calendar_lead_min"] * 60 <= now < leg["arrives"] + 7200:
                    k.update({"follow": leg["flight"], "calendar_last": leg["departs"]})
                    self.seen = None
                    self.trip = {"asked": leg["flight"], "name": "", "planned_out": leg["departs"],
                                 "planned_in": leg["arrives"], "off": 0, "off_found": False, "end": "flying",
                                 "box": True}
                    break
        if k["follow"]:
            plane = self.lookup()
            if plane:
                if plane["alt_baro"] != "ground" and not self.trip["off"]:
                    self.trip.update({"off": int(now), "off_found": self.seen is None})
                self.seen, self.heard = plane, now
        if self.trip:
            self.trip["departure"], self.trip["arrival"] = "Departure: ...", "Arrival: ..."

    def json(self, path, body=None):
        self.tick()
        if path == "/api/settings":
            self.kept.update(body or {})
            self.tick()
            return 200, dict(self.kept)
        if path == "/api/status":
            state = "looking" if not self.seen else "live" if self.clock.now - self.heard < 60 else "lost"
            s = {"divert": self.diverted, "calendar": {"legs": self.legs}, "tiles_done": 1, "tiles_total": 1}
            if self.kept["follow"]:
                s["follow"] = {"asked": self.kept["follow"], "state": state}
            if self.trip:
                s["trip"] = dict(self.trip)
            return 200, s
        if path == "/api/test" and "trip" in body:
            if not self.new_firmware:
                return 400, {"error": "divert"}
            needed = {"asked", "name", "from", "to", "planned_out", "planned_in", "first_eta", "off", "eta", "on",
                      "end", "box_until", "key_until"}  # trip.h from_json
            if not needed <= set(body["trip"]) or not body["trip"]["asked"]:
                return 400, {"error": "trip"}
            self.trip = {**body["trip"], "box": True}
            return 200, {"trip": True}
        raise AssertionError(path)

    def call(self, path, timeout=0):
        return 200, "image/bmp", BMP


class Rehearse(unittest.TestCase):
    def setUp(self):
        self.clock = Clock()
        self.stage = rehearsal.Stage(0)
        self.addCleanup(self.stage.httpd.server_close)
        self.stage.now = self.clock.time
        for name, new in (("time", mock.Mock(wraps=time, time=self.clock.time, sleep=self.clock.sleep)),
                          ("wait_for", self.clock.wait_for)):
            patch = mock.patch.object(rehearsal, name, new)
            patch.start()
            self.addCleanup(patch.stop)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.out = Path(folder.name)
        self.said = []

    def play(self, **firmware):
        self.screen = FakeSkyscope(self.stage, self.clock, **firmware)
        self.show = rehearsal.Rehearsal(self.screen, self.stage, "http://here", self.out, self.said.append)
        self.show.probe()
        return self.show

    def test_a_flight(self):
        f = rehearsal.flights()[0]
        self.assertTrue(90 * 60 < f.seconds < 150 * 60, f.seconds)
        f.takeoff = 10000
        self.assertIsNone(f.report(10000 - rehearsal.AT_GATE_S - 1))
        gate, end = f.report(9999), f.report(10000 + f.seconds + 5)
        self.assertEqual((gate["alt_baro"], gate["lat"], gate["lon"]), ("ground", *f.a[:2]))
        self.assertEqual((end["alt_baro"], end["lat"], end["lon"]), ("ground", *f.b[:2]))
        # Second by second it goes no faster than it says, nowhere else, and up and down in one piece.
        last, highest = None, 0
        for t in range(0, f.seconds, 10):
            p = f.report(10000 + t)
            if last:
                flown = rehearsal.distance_nm((last["lat"], last["lon"]), (p["lat"], p["lon"]))
                self.assertAlmostEqual(flown, (last["gs"] + p["gs"]) / 2 / 360, delta=0.05)
                self.assertLess(abs(p["alt_baro"] - last["alt_baro"]), 600)
            self.assertTrue(240 < p["track"] < 290, p["track"])
            last, highest = p, max(highest, p["alt_baro"])
        self.assertEqual(highest, rehearsal.CRUISE_FT)
        self.assertGreater(f.report(10000 + f.when_at(40))["baro_rate"], 500)
        self.assertLess(f.report(10000 + f.when_at(f.nm - 60))["baro_rate"], -500)
        f.hidden = True
        self.assertIsNone(f.report(10500))

    def test_answers(self):
        self.stage.set(rehearsal.BY_NAME["cruise"], 17)
        first, second = self.stage.flights
        self.assertEqual(self.stage.planned[0], (int(first.takeoff) - 17 * 60, int(first.landing) - 17 * 60))
        self.assertEqual(self.stage.planned[1][0], int(second.takeoff))
        # A Skyscope's own calendar address is a secret: neither passed on nor noted.
        status, kind, body, _ = self.stage.answer("/x.example/private-secret/basic.ics", {"Accept": "text/calendar"})
        self.assertEqual((status, kind, self.stage.unknown), (200, "text/calendar", []))
        self.assertEqual(body.count(b"BEGIN:VEVENT"), body.count(b"END:VEVENT"))
        self.assertIn(b"SUMMARY:UA 1234 ORD-DEN\r\n", body)
        # Its route from both services, and the aircraft said to be made up.
        _, _, reply = self.stage.post("/api.adsb.lol/api/0/routeset",
                                      b'{"planes": [{"callsign": "UAL1234"}, {"callsign": "X1"}]}')
        self.assertEqual([r["airport_codes"] for r in json.loads(reply)], ["KORD-KDEN", "unknown"])
        _, _, reply, _ = self.stage.answer("/hexdb.io/api/v2/routes/SKW5123", {})
        self.assertEqual([a["icao"] for a in json.loads(reply)["airports"]], ["KDEN", "KSFO"])
        _, _, reply, _ = self.stage.answer("/api.adsb.lol/v2/callsign/UAL1234", {})
        self.assertTrue(json.loads(reply)["simulated"] and len(json.loads(reply)["ac"]) == 1)

    def test_every_scene(self):
        show = self.play()
        for late in (0, 17, -90):
            for scene in rehearsal.SCENES:
                with self.subTest(scene=scene.name, late=late):
                    show.late = late
                    self.assertTrue(show.play(scene), self.said[-3:])
                    self.assertEqual(self.screen.kept["follow"],
                                     self.stage.flights[scene.leg].followed if scene.state else "")
                    trip, flight = self.screen.trip, self.stage.flights[scene.leg]
                    if scene.state or scene.end:
                        self.assertEqual(trip["planned_out"], self.stage.planned[scene.leg][0])
                        self.assertEqual(trip["end"], scene.end or "flying")
                        self.assertTrue(trip["box"])
                    if scene.name in ("climb", "cruise", "lost", "descent", "landing", "landed", "gone"):
                        self.assertEqual((trip["off"], trip["off_found"]), (int(flight.takeoff), False))
                        self.assertEqual(trip["off"] - trip["planned_out"], late * 60)
                    if scene.name == "takeoff":
                        self.assertFalse(trip["off_found"])
                        self.assertAlmostEqual(trip["off"] - trip["planned_out"], late * 60, delta=60)
                    if scene.name in ("before", "looking", "gate", "next"):
                        self.assertFalse(trip.get("off") and trip["end"] == "flying")

    def test_left_alone_it_goes_on(self):
        # From the gate, off by itself five minutes on, with nothing more asked.
        show = self.play()
        self.assertTrue(show.command("gate"))
        self.assertTrue(self.clock.wait_for(lambda: self.screen.json("/api/status")[1]["trip"]["off"], 400, 5))
        self.assertFalse(self.screen.trip["off_found"])

    def test_older_firmware(self):
        show = self.play(new_firmware=False)
        self.assertFalse(show.hands_over)
        self.assertFalse(show.command("landed"))
        self.assertTrue(show.command("cruise"))
        self.assertTrue(self.screen.trip["off_found"])

    def test_commands(self):
        show = self.play()
        self.assertTrue(show.command("late 17"))  # before any scene: kept for the next
        self.assertTrue(show.command("cruise") and show.late == 17)
        self.assertTrue(show.command("snap") and (self.out / "cruise.png").read_bytes().startswith(b"\x89PNG"))
        self.assertTrue(show.command('trip {"name": "ABC123"}') and self.screen.trip["name"] == "ABC123")
        self.assertTrue(show.command("set theme light") and self.screen.kept["theme"] == "light")
        for wrong in ("late x", "late 500", "set follow X", "set password x", "set calendar_url x", "set nothing 1",
                      "set theme", "trip x", "snap ../x", "dance"):
            self.assertFalse(show.command(wrong), wrong)
        self.assertTrue(show.command("help") and show.command("list") and show.command("now") and show.command(""))
        self.assertTrue(show.command("again"))

    def test_told_from_another_terminal(self):
        show = self.play()
        commands = queue.Queue()
        done = []
        commands.put(("now", mock.Mock(put=done.append)))
        with mock.patch.object(show, "command", side_effect=OSError("gone")), mock.patch("builtins.print"):
            commands.put(("quit", None))
            rehearsal.run_commands(show, commands)
        self.assertFalse(done[0][0])  # a Skyscope that did not answer ends the command, not the rehearsal
        self.assertIn("gone", done[0][1])


class PutBack(unittest.TestCase):
    def test_a_made_up_calendar_goes(self):
        # Its address is never sent by the Skyscope, so it is in no settings kept: taken away where there was none.
        for had in (False, True):
            sent = []
            now = {"calendar_set": True, "theme": "light"}

            def answer(path, body=None):
                if body is not None:
                    sent.append(body)
                    now.update({"calendar_set": had, "theme": "dark"})
                return 200, dict(now)

            with mock.patch.object(rehearsal.device_test.time, "sleep"):
                self.assertTrue(rehearsal.device_test.put_back(mock.Mock(json=answer),
                                                               {"calendar_set": had, "theme": "dark"}))
            self.assertEqual(sent[0].get("calendar_url"), None if had else "")

    def test_its_own_calendar_goes_on(self):
        # A flight of its own come due meanwhile is followed again at once: that counts as put back, and no other
        # setting left different does.
        original = {"calendar_set": True, "follow": "", "calendar_follow": "", "calendar_last": 5, "theme": "dark"}
        following = {**original, "follow": "UA9", "calendar_follow": "UA9", "calendar_last": 9}
        for now, ok in ((following, True), ({**following, "theme": "light"}, False),
                        ({**following, "calendar_follow": ""}, False)):
            with mock.patch.object(rehearsal.device_test.time, "sleep"):
                screen = mock.Mock(json=lambda path, body=None: (200, dict(now)))
                self.assertEqual(rehearsal.device_test.put_back(screen, original), ok)


if __name__ == "__main__":
    unittest.main()
