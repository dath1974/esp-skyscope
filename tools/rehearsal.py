#!/usr/bin/env python3
"""A flight from a calendar rehearsed on a real Skyscope, to look at on its glass and to work on how it looks.

    tools/rehearsal.py <address> [--port 8095]           then type a scene, or help
    tools/rehearsal.py <address> --play gate,cruise,landed    those scenes, a picture of each, and done
    tools/rehearsal.py --tell "cruise" [--port 8095]     a command for the one running, from another terminal
    tools/rehearsal.py --list                            the scenes

The Skyscope is sent to this machine for every request (the test API's divert, which restarts it), and is given a
made-up calendar: two flights, Chicago to Denver and on to San Francisco, with a few other events around them.
Everything on the glass comes about as it does with a real calendar: the Skyscope reads it, begins following the
flight, finds it, and works out its times. The flights are flown here by the clock, at real speeds, over the real
maps (tools/screenshots.py's Studio passes those on), and credited as simulated.

A scene is a point in the first flight's time: the calendar is written anew around it, and the flight goes on from
there by itself (from `gate` it leaves five minutes later). Two things a Skyscope would only have from watching the
whole flight are handed to it (the test API's {"trip": ...}): when it took off, for a scene in the air, and a
landing at once in `landed`, which otherwise takes ten minutes on the ground (`landing` shows that one as it is).

The glass is free to touch meanwhile. Pictures go to tests/build/rehearsal/<board>/. The Skyscope keeps its own map,
colors and units (`set` tries others); only its place is another (Chicago O'Hare). At the end everything is put
back, as tests/device_test.py does (`tests/device_test.py <address> --restore` if it could not). A Skyscope with a
calendar of its own keeps it: the made-up one is the answer to its address while it is sent here, and the address is
never shown.

Python's standard library only.
"""

import argparse
import bisect
import http.server
import json
import math
import queue
import signal
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import screenshots  # noqa: E402
from screenshots import BOARDS, PLACES, Sky, Studio, device_test, mock_services  # noqa: E402

Glass, Screen = device_test.Glass, device_test.Screen
wait_for = device_test.wait_for

NM_PER_RADIAN = 3440.065
CRUISE_KT, CRUISE_FT = 460, 36000
AT_GATE_S = 20 * 60  # heard on the ground this long before it leaves
TURN_S = 75 * 60  # from the first flight's landing to the second's departure
NEVER = 4_000_000_000  # calendar_last: every flight begun already, so none is begun
LEAD_MIN = 30


def great_circle(a, b, share: float):
    """The place `share` (0 to 1) of the way from a to b, and the heading there, in degrees."""
    def vector(p):
        la, lo = math.radians(p[0]), math.radians(p[1])
        return math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)

    va, vb = vector(a), vector(b)
    angle = math.acos(max(-1.0, min(1.0, sum(x * y for x, y in zip(va, vb)))))

    def at(s):
        ka, kb = math.sin((1 - s) * angle) / math.sin(angle), math.sin(s * angle) / math.sin(angle)
        x, y, z = (ka * p + kb * q for p, q in zip(va, vb))
        return math.degrees(math.asin(max(-1.0, min(1.0, z)))), math.degrees(math.atan2(y, x))

    # Its heading: from a little before to a little after, along the line.
    (la1, lo1), (la2, lo2) = (tuple(map(math.radians, at(s))) for s in (max(0, share - 1e-4), min(1, share + 1e-4)))
    heading = math.degrees(math.atan2(math.sin(lo2 - lo1) * math.cos(la2), math.cos(la1) * math.sin(la2) -
                                      math.sin(la1) * math.cos(la2) * math.cos(lo2 - lo1))) % 360
    return (*at(share), heading)


def distance_nm(a, b) -> float:
    la1, lo1, la2, lo2 = map(math.radians, (*a[:2], *b[:2]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * NM_PER_RADIAN * math.asin(math.sqrt(h))


def between(x: float, points) -> float:
    """`points` ((x, y), ...) as a line, read at x."""
    for (x0, y0), (x1, y1) in zip(points, points[1:]):
        if x <= x1:
            return y0 + (y1 - y0) * max(0.0, x - x0) / (x1 - x0)
    return points[-1][1]


class Flight:
    """One flight, all of it a matter of the time since it took off."""

    def __init__(self, title: str, followed: str, start: str, end: str, plane: dict):
        self.title, self.followed, self.start, self.end, self.plane = title, followed, start, end, plane
        self.a, self.b = PLACES[start], PLACES[end]
        self.nm = distance_nm(self.a, self.b)
        self.takeoff = 0.0  # when it leaves the ground (Unix seconds)
        self.hidden = False  # out of reach of every receiver
        # How far it has come at each second.
        self.gone = [0.0]
        while self.gone[-1] < self.nm:
            self.gone.append(self.gone[-1] + self.speed(self.gone[-1]) / 3600)
        self.seconds = len(self.gone) - 1

    def speed(self, nm: float) -> float:
        out = between(nm, ((0, 145), (15, 280), (100, CRUISE_KT)))
        back = between(self.nm - nm, ((0, 135), (15, 190), (40, 280), (120, CRUISE_KT)))
        return min(out, back)

    def altitude(self, nm: float) -> float:
        return min(self.a[2] + nm * 330, CRUISE_FT, self.b[2] + (self.nm - nm) * 318)

    def when_at(self, nm: float) -> int:
        """Seconds after its takeoff when it has come `nm`."""
        return bisect.bisect_left(self.gone, min(nm, self.gone[-1]))

    @property
    def landing(self) -> float:
        return self.takeoff + self.seconds

    def report(self, now: float):
        """The aircraft as a receiver has it at `now`; None while none does."""
        if self.hidden or now < self.takeoff - AT_GATE_S:
            return None
        since = now - self.takeoff
        ground = {**self.plane, "alt_baro": "ground", "gs": 0, "seen_pos": 0.4}
        if since < 0:
            return {**ground, "lat": self.a[0], "lon": self.a[1]}
        if since >= self.seconds:
            return {**ground, "lat": self.b[0], "lon": self.b[1]}
        nm = self.gone[int(since)]
        nm += (self.gone[int(since) + 1] - nm) * (since % 1)
        lat, lon, heading = great_circle(self.a, self.b, min(1.0, nm / self.nm))
        rate = (self.altitude(nm + 0.5) - self.altitude(nm - 0.5)) * self.speed(nm) / 60
        return {**self.plane, "lat": round(lat, 6), "lon": round(lon, 6), "alt_baro": int(self.altitude(nm)) // 25 * 25,
                "gs": round(self.speed(nm)), "track": round(heading, 1) % 360, "baro_rate": round(rate / 64) * 64,
                "seen_pos": 0.4}


def flights():
    return [Flight("UA 1234 ORD-DEN", "UA1234", "KORD", "KDEN",
                   {"hex": "a1b234", "flight": "UAL1234 ", "r": "N12345", "t": "B738", "desc": "BOEING 737-800",
                    "ownOp": "MADE UP", "squawk": "2345", "category": "A3"}),
            # Flown by a regional airline under a callsign of its own, as a person writes it in brackets.
            Flight("UA 5123 DEN-SFO [SKW5123]", "SKW5123", "KDEN", "KSFO",
                   {"hex": "a1b512", "flight": "SKW5123 ", "r": "N51235", "t": "E75L", "desc": "EMBRAER ERJ-175",
                    "ownOp": "MADE UP", "squawk": "5123", "category": "A3"})]


class Scene:
    """A point in the flights' time. `at(flight)`: how long ago the flight it is about took off; `leg`: which flight.
    `state`: what the Skyscope comes to say of it (follow.h's phases), "" when none is followed; `end`: the times
    handed to it as over, landed or lost."""

    def __init__(self, name, about, at, leg=0, state="live", end="", hidden=False):
        self.name, self.about, self.at, self.leg, self.state, self.end, self.hidden = \
            name, about, at, leg, state, end, hidden


SCENES = [
    Scene("before", "three hours to go: the next flight in the status line, nothing followed", lambda f: -3 * 3600,
          state=""),
    Scene("looking", "due to leave in ten minutes, and not found yet", lambda f: -600, state="looking", hidden=True),
    Scene("gate", "found on the ground; it leaves by itself five minutes from now", lambda f: -300),
    Scene("takeoff", "found on the ground, then off (its takeoff seen by the Skyscope itself)", lambda f: -600),
    Scene("climb", "40 miles out, climbing", lambda f: f.when_at(40)),
    Scene("cruise", "a little before half-way, at its cruise", lambda f: f.when_at(f.nm * 0.45)),
    Scene("lost", "the same, then out of reach: carried on, estimated (takes a minute)",
          lambda f: f.when_at(f.nm * 0.45), state="lost"),
    Scene("descent", "60 miles to go, coming down", lambda f: f.when_at(f.nm - 60)),
    Scene("landing", "on final; the Skyscope takes it as landed after ten minutes on the ground",
          lambda f: f.when_at(f.nm - 4)),
    Scene("landed", "landed a minute ago: the box that stays after", lambda f: f.seconds + 60, state="", end="landed"),
    Scene("gone", "lost for good on the way", lambda f: f.when_at(f.nm * 0.6), state="", end="lost", hidden=True),
    Scene("next", "the first flight landed, the second found at its gate", lambda f: -300, leg=1),
]
BY_NAME = {s.name: s for s in SCENES}


class Stage(Studio):
    """What the Skyscope asks, answered: the calendar, the flights and their routes made up here, a made-up sky around
    the place, and the rest as for the pictures (the maps are the real ones)."""

    def __init__(self, port: int):
        super().__init__(port)
        self.flights = flights()
        self.planned = [(0, 0), (0, 0)]  # each flight's times in the calendar
        self.now = time.time

    def set(self, scene: Scene, late_min: int):
        """The flights' times for a scene, the first `late_min` minutes behind the calendar (or ahead, below 0)."""
        first, second = self.flights
        now = int(self.now())
        if scene.leg == 0:
            first.takeoff = now - scene.at(first)
            second.takeoff = first.landing + TURN_S
        else:
            second.takeoff = now - scene.at(second)
            first.takeoff = second.takeoff - TURN_S - first.seconds
        for i, f in enumerate(self.flights):
            f.hidden = scene.hidden and i == scene.leg
        late = [late_min * 60 if i == scene.leg else 0 for i in range(2)]
        self.planned = [(int(f.takeoff - l), int(f.landing - l)) for f, l in zip(self.flights, late)]

    def aircraft(self):
        now = self.now()
        return [p for p in (f.report(now) for f in self.flights) if p] + super().aircraft()

    def calendar(self) -> bytes:
        stamp = lambda t: time.strftime("%Y%m%dT%H%M%SZ", time.gmtime(t))
        day = lambda t: time.strftime("%Y%m%d", time.gmtime(t))
        lines = ["BEGIN:VCALENDAR", "PRODID:-//Skyscope//Rehearsal//EN", "VERSION:2.0"]

        def event(uid, title, start, end, *more):
            lines.extend(["BEGIN:VEVENT", f"UID:{uid}", start, end, *more, f"SUMMARY:{title}", "END:VEVENT"])

        for i, (f, (leaves, lands)) in enumerate(zip(self.flights, self.planned)):
            event(f"flight{i}", f.title, "DTSTART:" + stamp(leaves), "DTEND:" + stamp(lands))
        leaves, lands = self.planned[0][0], self.planned[1][1]
        event("briefing", "Crew briefing", "DTSTART:" + stamp(leaves - 5400), "DTEND:" + stamp(leaves - 3600))
        event("dinner", "Dinner with a friend who has a rather long name", "DTSTART:" + stamp(lands + 7200),
              "DTEND:" + stamp(lands + 12600))
        meeting = leaves - 9 * 86400
        event("standup", "Team meeting", "DTSTART:" + stamp(meeting), "DTEND:" + stamp(meeting + 1800),
              "RRULE:FREQ=WEEKLY;COUNT=10")
        event("off", "Day off", "DTSTART;VALUE=DATE:" + day(leaves + 2 * 86400),
              "DTEND;VALUE=DATE:" + day(leaves + 4 * 86400))
        return ("\r\n".join(lines + ["END:VCALENDAR"]) + "\r\n").encode()

    def route_of(self, callsign: str):
        """The airports of one of the flights: [(ICAO code, latitude, longitude), ...]; None for another."""
        f = next((f for f in self.flights if f.plane["flight"].strip() == callsign.strip().upper()), None)
        return f and [(f.start, *f.a[:2]), (f.end, *f.b[:2])]

    def answer(self, path: str, asked):
        # A calendar, whatever its address: a Skyscope's own is a secret, so it is neither passed on nor noted.
        if "text/calendar" in (asked.get("Accept") or ""):
            return 200, "text/calendar", self.calendar(), {}
        if path.startswith("/hexdb.io/api/v2/routes/"):
            callsign = urllib.parse.unquote(path.rsplit("/", 1)[1])
            route = self.route_of(callsign)
            if route:
                airports = [{"icao": i, "iata": i[1:], "latitude": la, "longitude": lo} for i, la, lo in route]
                return 200, "application/json", json.dumps({"callsign": callsign, "airports": airports}).encode(), {}
        return super().answer(path, asked)

    def post(self, path: str, body: bytes):
        status, kind, reply = super().post(path, body)
        if status != 200:
            return status, kind, reply
        routes = json.loads(reply)
        for r in routes:
            route = self.route_of(r["callsign"])
            if route:
                r.update({"airport_codes": "-".join(i for i, *_ in route), "plausible": True,
                          "_airports": [{"icao": i, "iata": i[1:], "lat": la, "lon": lo} for i, la, lo in route]})
        return status, kind, json.dumps(routes).encode()


HELP = """A scene by its name (list names them), or:
  late 17 | late -5 | late 0    the flight that far behind the calendar (ahead below 0), from this scene on
  again                         this scene from its start (after new firmware, too)
  snap [name]                   a picture of the glass
  all                           every scene, a picture of each
  calendar                      the calendar's page: day, week and month, a picture of each
  set <setting> <value>         a setting tried out (set theme light, set flight_box_min 5): put back at the end
  trip {"name": "ABC123"}       the box's times with these changed (as GET /api/status has them in "trip")
  now                           what the Skyscope says of the flight
  list, help, quit"""
# Settings the rehearsal needs as they are, or that are not for trying out.
KEPT = {"password", "follow", "follow_hex", "feed", "receiver_url", "lat", "lon", "located", "place", "custom_url"}


class Rehearsal:
    def __init__(self, screen, stage: Stage, origin: str, out: Path, say=print):
        self.screen, self.stage, self.origin, self.out, self.say = screen, stage, origin, out, say
        self.glass = Glass(screen)
        self.scene, self.late = None, 0
        self.hands_over = True  # this firmware takes {"trip": ...}
        self.airlines = ["UA", "DL"]

    # ---- the Skyscope

    def status(self) -> dict:
        return self.screen.json("/api/status")[1]

    def settings(self, change: dict) -> bool:
        status, answer = self.screen.json("/api/settings", change)
        if status != 200:
            self.say(f"  refused: {(answer or {}).get('error')}")
        return status == 200

    def hand_over(self, change: dict) -> bool:
        """The last flight's times on the Skyscope with `change` made to them."""
        if not self.hands_over:
            return False
        now = self.status().get("trip") or {}
        trip = {"asked": "", "name": "", "from": "", "to": "", "end": "flying", "off_found": False,
                **{k: 0 for k in ("planned_out", "planned_in", "first_eta", "off", "eta", "on")}}
        trip = {k: now.get(k, v) for k, v in trip.items()}
        trip.update({"box_until": int(time.time()) + 86400, "key_until": 0, **change})
        status, _ = self.screen.json("/api/test", {"trip": trip})
        if status != 200:
            self.say("  the Skyscope did not take those times")
        return status == 200

    def ready(self) -> bool:
        """Sent here still (a restart by its power undoes it), and its settings as the rehearsal needs them."""
        if wait_for(self.screen.up, 60, 1) is None:
            self.say("  the Skyscope does not answer")
            return False
        if self.status().get("divert") != self.origin:
            self.say("Sent here for every request (the Skyscope restarts)")
            if not device_test.divert(self.screen, self.origin):
                self.say(f"  it did not come back sent here: can it reach {self.origin}?")
                return False
            self.screen.json("/api/test", {"tally": "aside"})
        return True

    def probe(self):
        """Whether the firmware takes a flight's times: one that does names them when they are wrong."""
        status, answer = self.screen.json("/api/test", {"trip": {}})
        self.hands_over = (answer or {}).get("error") == "trip"
        if not self.hands_over:
            self.say("This firmware cannot be handed a flight's times: `landed` and `gone` are left out, and in the "
                     "air the Skyscope says when it found the flight, not when it took off. Install this version for "
                     "them.")

    # ---- scenes

    def play(self, scene: Scene) -> bool:
        if scene.end and not self.hands_over:
            self.say(f"{scene.name}: not with this firmware")
            return False
        if not self.ready():
            return False
        self.say(f"{scene.name}: {scene.about}" + (f" ({abs(self.late)} min {'late' if self.late > 0 else 'early'})"
                                                  if self.late else ""))
        self.scene = scene
        stage = self.stage
        # Nothing followed, and nothing begun until the new calendar is read; another airline has it read at once.
        if not self.settings({"follow": "", "calendar_last": NEVER}):
            return False
        stage.set(scene, self.late)
        if scene.name == "takeoff":  # off as soon as it is found: half a minute from now
            behind = stage.flights[0].takeoff - (int(time.time()) + 30)
            stage.planned = [(int(a - behind), int(b - behind)) for a, b in stage.planned]
        self.airlines.reverse()
        self.settings({"calendar_airline": self.airlines[0]})
        wanted = [a for a, _ in stage.planned]
        read = wait_for(lambda: wanted[scene.leg] in [leg["departs"] for leg in
                                                     (self.status().get("calendar") or {}).get("legs", [])], 45, 1)
        if not read:
            self.say("  the made-up calendar was not read. A calendar of the Skyscope's own at an http:// address is "
                     "on your network, and cannot be stood in for")
            return False
        flight = stage.flights[scene.leg]
        if scene.end:
            self.settings({"calendar_last": wanted[0]})  # the first flight done; the second still to come
            time.sleep(2)
            took = self.hand_over({"asked": flight.followed, "name": flight.plane["flight"].strip(),
                                   "from": flight.start, "to": flight.end, "planned_out": wanted[0],
                                   "planned_in": stage.planned[0][1],
                                   "off": int(flight.takeoff), "off_found": False, "first_eta": 0, "eta": 0,
                                   "on": int(time.time()) - 60, "end": scene.end})
            return took and self.shown()
        # One far ahead of the calendar still begins: followed from that much sooner.
        ahead = int(wanted[scene.leg] - time.time()) // 60 + 15 if scene.state else 0
        self.settings({"calendar_last": wanted[0] if scene.leg else 0,
                       "calendar_lead_min": min(240, max(LEAD_MIN, ahead))})
        if not scene.state:
            return self.shown()
        first = "looking" if scene.state == "looking" else "live"
        if not self.until(flight, first, 60):
            return False
        if scene.name == "takeoff":
            flight.takeoff = int(time.time()) + 5
            second = stage.flights[1]
            second.takeoff = flight.landing + TURN_S
            self.say("  found; off it goes")
            if not wait_for(lambda: (self.status().get("trip") or {}).get("off"), 45, 1):
                self.say("  its takeoff was not seen")
                return False
        elif scene.at(flight) > 0:
            self.hand_over({"off": int(flight.takeoff), "off_found": False})
        if scene.state == "lost":
            flight.hidden = True
            self.say("  out of reach now: a minute until the Skyscope says so")
            if not self.until(flight, "lost", 120):
                return False
        return self.shown()

    def until(self, flight: Flight, state: str, seconds: float) -> bool:
        def there():
            f = self.status().get("follow") or {}
            return f.get("asked") == flight.followed and f.get("state") == state

        if wait_for(there, seconds, 1):
            return True
        now = (self.status().get("follow") or {}).get("state", "not followed")
        self.say(f"  {flight.followed} is not {state} yet: {now}")
        return False

    def shown(self) -> bool:
        """Once the map is drawn: what the Skyscope says."""
        def drawn():
            s = self.status()
            return s.get("tiles_done", 0) >= s.get("tiles_total", 0)

        time.sleep(3)
        wait_for(drawn, 40, 1)
        self.tell_now()
        return True

    def tell_now(self):
        s = self.status()
        follow, trip = s.get("follow") or {}, s.get("trip") or {}
        self.say(f"  following {follow['asked']}: {follow.get('state')}" if follow.get("asked") else
                 "  following none")
        if trip.get("departure"):
            where = "on the glass" if trip.get("box") else "its key on the glass" if trip.get("key") else "not shown"
            self.say(f"  {trip.get('title', trip.get('asked'))}  ({where})")
            self.say(f"  {trip['departure']}\n  {trip.get('arrival')}")

    def snap(self, name: str) -> bool:
        status, _, body = self.screen.call("/api/screenshot", timeout=30)
        if status != 200 or not body.startswith(b"BM"):
            self.say(f"  no picture: HTTP {status}")
            return False
        self.out.mkdir(parents=True, exist_ok=True)
        path = self.out / f"{name}.png"
        path.write_bytes(screenshots.bmp_to_png(body, self.out.name in screenshots.ROUND))
        self.say(f"  {path}")
        return True

    def calendar_page(self) -> bool:
        ui = self.glass.ui()
        def there():
            now = self.glass.ui()
            return now.get("calendar") or now.get("calendar_panel")
        beside = bool(ui.get("calendar_panel"))
        if not there():
            if not ui.get("status_opens_calendar"):
                self.say("  the status line opens no calendar now: a scene first")
                return False
            self.glass.tap(ui["status_at"]["x"], ui["status_at"]["y"])
        page = wait_for(there, 5, 0.5)
        if not page:
            self.say("  the calendar's page did not open")
            return False
        ok = True
        for i, view in enumerate(("day", "week", "month")):
            self.glass.tap(page["tabs"][i]["x"], page["tabs"][i]["y"])
            time.sleep(1)
            ok = self.snap(f"calendar-{view}") and ok
        if not beside:
            self.glass.tap(page["close"]["x"], page["close"]["y"])
        else:  # beside the map: back to the view it had
            i = ("day", "week", "month").index(page["view"])
            self.glass.tap(page["tabs"][i]["x"], page["tabs"][i]["y"])
        return ok

    # ---- commands

    def command(self, line: str) -> bool:
        """One command carried out; false when it did not go as it should."""
        word, _, rest = line.strip().partition(" ")
        rest = rest.strip()
        if word in BY_NAME:
            return self.play(BY_NAME[word])
        if word == "late":
            try:
                late = int(rest)
            except ValueError:
                late = 999
            if abs(late) > 120:
                self.say("  late <minutes>, -120 to 120")
                return False
            self.late = late
            return self.play(self.scene) if self.scene else True
        if word == "again":
            return self.play(self.scene or BY_NAME["gate"])
        if word == "snap":
            name = rest or (self.scene.name if self.scene else "glass")
            if not all(c.isalnum() or c in "-_" for c in name):
                self.say("  a name of letters, digits and dashes")
                return False
            return self.snap(name)
        if word == "all":
            return self.play_all([s for s in SCENES if self.hands_over or not s.end])
        if word == "calendar":
            return self.calendar_page()
        if word == "set":
            return self.try_setting(rest)
        if word == "trip":
            try:
                change = json.loads(rest)
            except ValueError:
                change = None
            if not isinstance(change, dict):
                self.say('  trip {"name": "ABC123"}')
                return False
            took = self.hand_over(change)
            time.sleep(1)
            self.tell_now()
            return took
        if word == "now":
            self.tell_now()
            return True
        if word == "list":
            self.say("\n".join(f"  {s.name:9} {s.about}" for s in SCENES))
            return True
        if word:
            self.say(HELP)
        return word in ("", "help")

    def play_all(self, scenes) -> bool:
        ok = True
        for scene in scenes:
            ok = (self.play(scene) and self.snap(scene.name)) and ok
        return ok

    def try_setting(self, rest: str) -> bool:
        key, _, value = rest.partition(" ")
        if not value or key in KEPT or (key.startswith("calendar_") and key != "calendar_panel"):
            self.say("  set <setting> <value>, one that the rehearsal does not need as it is")
            return False
        try:
            value = json.loads(value)
        except ValueError:
            pass  # words
        if key not in self.screen.json("/api/settings")[1]:
            self.say(f"  no setting {key}")
            return False
        if not self.settings({key: value}):
            return False
        time.sleep(3)
        self.say(f"  {key} is {json.dumps(value)} until the end")
        return wait_for(self.screen.up, 60, 1) is not None  # turning the glass restarts it


class Prompter:
    """Commands from another terminal (--tell) or a program, on this machine alone: POST a line to
    127.0.0.1:<port + 1000>, answered with what it came to say. A web page cannot send the header it asks for."""

    def __init__(self, port: int, commands: queue.Queue):
        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_POST(self):
                length = min(int(self.headers.get("Content-Length") or 0), 4096)
                line = self.rfile.read(length).decode("utf-8", "replace")
                if self.headers.get("X-Rehearsal") != "1":
                    self.send_error(403)
                    return
                reply = queue.Queue()
                commands.put((line, reply))
                ok, said = reply.get()
                body = said.encode()
                self.send_response(200 if ok else 409)
                self.send_header("Content-Type", "text/plain; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", port + 1000), Handler)
        self.httpd.daemon_threads = True
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()


def tell(port: int, line: str) -> int:
    request = urllib.request.Request(f"http://127.0.0.1:{port + 1000}/", data=line.encode(),
                                     headers={"X-Rehearsal": "1"})
    try:
        with urllib.request.urlopen(request, timeout=1800) as r:
            print(r.read().decode())
            return 0
    except urllib.error.HTTPError as e:
        print(e.read().decode())
    except OSError as e:
        print(f"No rehearsal is running here on port {port}: {e}")
    return 1


def from_keyboard(commands: queue.Queue):
    for line in sys.stdin:
        commands.put((line, None))
    commands.put(("quit", None))


def run_commands(rehearsal: Rehearsal, commands: queue.Queue):
    """Each command in turn, until quit."""
    while True:
        line, reply = commands.get()
        if line.strip() in ("quit", "exit"):
            if reply:
                reply.put((True, "Ending: everything is put back"))
                time.sleep(0.5)  # for the answer to go
            return
        said = []

        def say(words):
            print(words)
            said.append(words)

        rehearsal.say = say
        try:
            ok = rehearsal.command(line)
        except (OSError, ValueError, KeyError, TypeError) as e:  # restarting, or an answer cut short
            say(f"  that did not work ({type(e).__name__}: {e}); again tries this scene once more")
            ok = False
        if reply:
            reply.put((ok, "\n".join(said)))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("address", nargs="?", help="the Skyscope's address (an IP or name.local)")
    parser.add_argument("--port", type=int, default=8095, help="this machine's port for the Skyscope's requests")
    parser.add_argument("--play", default="", help="these scenes (or all), a picture of each, and done")
    parser.add_argument("--tell", metavar="COMMAND", help="a command for the rehearsal running on this machine")
    parser.add_argument("--list", action="store_true", help="the scenes")
    args = parser.parse_args()
    if args.tell is not None:
        sys.exit(tell(args.port, args.tell))
    if args.list or not args.address:
        print("\n".join(f"{s.name:9} {s.about}" for s in SCENES))
        return
    names = [n for n in args.play.split(",") if n]
    unknown = [n for n in names if n not in BY_NAME and n != "all"]
    if unknown:
        raise SystemExit(f"No scene {', '.join(unknown)}: --list names them")
    sys.stdout.reconfigure(line_buffering=True)

    screen = Screen(args.address)
    if wait_for(screen.up, 30, 1) is None:
        raise SystemExit(f"No Skyscope answers at {screen.base}")
    if screen.json("/api/status")[1].get("divert") is None:
        raise SystemExit("This firmware has no test API (test_api: false)")
    saved = device_test.kept_settings(args.address)
    if saved.exists():
        raise SystemExit(f"A run before could not put the settings back: tests/device_test.py {args.address} "
                         f"--restore ({saved})")
    status, original = screen.json("/api/settings")
    if status != 200:
        raise SystemExit("The Skyscope gave no settings")
    board = screenshots.board_of(screen)
    out = ROOT / "tests" / "build" / "rehearsal" / (BOARDS[board][0] if board else "skyscope")

    stage = Stage(args.port).start()
    commands = queue.Queue()
    Prompter(args.port, commands)
    place = "KORD"
    lat, lon, elevation, _, _, town = PLACES[place]
    stage.place(Sky(place, lat, lon, elevation, None, 20, False), lat, lon, town)
    origin = f"http://{device_test.own_address_toward(args.address)}:{stage.port}"
    rehearsal = Rehearsal(screen, stage, origin, out)
    signal.signal(signal.SIGTERM, signal.default_int_handler)  # stopped: everything put back all the same
    saved.parent.mkdir(parents=True, exist_ok=True)
    saved.write_text(json.dumps(original))
    ok = True
    try:
        if not rehearsal.ready():
            raise SystemExit(1)
        change = {"lat": lat, "lon": lon, "located": True, "place": place, "feed": "receiver", "follow": "",
                  "receiver_url": origin + "/data/aircraft.json", "calendar_lead_min": LEAD_MIN, "calendar_last": NEVER,
                  "calendar_airline": "", "sleep_min": 0, "bedtime": False, "tour": False}
        if not original.get("calendar_set"):
            change["calendar_url"] = mock_services.CALENDAR_URL
        if "volume" in original:
            change["volume"] = 0  # no chimes for made-up aircraft
        if not rehearsal.settings(change):
            raise SystemExit(1)
        rehearsal.probe()
        if names:
            scenes = [s for s in SCENES if rehearsal.hands_over or not s.end] if "all" in names else \
                [BY_NAME[n] for n in names]
            ok = rehearsal.play_all(scenes)
        else:
            print(HELP)
            if sys.stdin.isatty():
                threading.Thread(target=from_keyboard, args=(commands,), daemon=True).start()
            run_commands(rehearsal, commands)
    except KeyboardInterrupt:
        print("Stopped")
    finally:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        print("Everything put back, and the Skyscope sent back to the world (it restarts)")
        try:
            # No made-up flight followed, nor its calendar kept, once it asks the real services again.
            screen.json("/api/settings", {"follow": "", "calendar_last": NEVER,
                                          **({} if original.get("calendar_set") else {"calendar_url": ""})})
            screen.json("/api/test", {"tally": "back"})
            back = device_test.divert(screen, "")
        except (OSError, ValueError):
            back = False
        if not back:
            print("THE SKYSCOPE MAY STILL BE SENT HERE: power it off and on")
        if device_test.put_back(screen, original):
            saved.unlink()
            print("Settings put back")
        else:
            print(f"SETTINGS NOT PUT BACK: kept in {saved}; tests/device_test.py {args.address} --restore")
            ok = False
        stage.stop()
        ok = ok and back
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
