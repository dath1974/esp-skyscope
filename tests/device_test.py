#!/usr/bin/env python3
"""Tests on a real Skyscope, over its web API: what the host tests cannot reach (the web server, the settings as the
Skyscope keeps them, its own HTTP client, its memory as it runs).

    tests/device_test.py <address> [--port N] [--no-touch] [--maps] [--reboot] [--sleep] [--mock [--install IMAGE]]
    tests/device_test.py <address> [--port N] --soak MINUTES [--churn MINUTES] [--asleep MINUTES]
    tests/device_test.py <address> --public
    tests/device_test.py <address> --restore

Each run but --public takes [--way own|portrait|landscape|both]: which way up the glass is while it runs. "own" (unless
given) is the panel's own, nothing turned; "both" goes through every group chosen in portrait and again in landscape,
the panel's own way first. A board whose firmware turns no picture (its file names no lvgl rotation) says so by staying
as it is: the way it cannot take is left out of "both", and fails a run that asked for it alone. A square or round glass
has one way.

Every run but --public is against a mock this script serves (tests/mock_feed.py, port 8095 or --port: Skyscopes tested at
once each need their own, and their own run of this script), and asks nothing of a
public service, so it goes the same way every time and on every board: the Skyscope is sent to the mock (the test API's
/api/test {"divert": ...}, which restarts it), where every request it makes of a public service (all HTTPS) goes, as
/<server>/<path>, until the end,
when it is sent back (another restart). The mock stands in for the ADS-B exchanges, every map's tiles, the FAA's
airspace, runways and airports, the weather and the weather radar, place search and the update server
(tests/mock_services.py says what each answers), and the run checks that it answered every request. The Skyscope is
set to a test place (New York JFK) and the mock's receiver. It needs the test API (`test_api: true`), and the Skyscope
must reach this machine (WSL: networkingMode=mirrored).

--public is the other way around: the public services themselves, each asked at the test place, to know they still
answer as the Skyscope expects (what the mock stands in for). It is not repeatable (the sky and the services change), and
needs no test API but for the weather page.

Every setting it changes is put back at the end, pass or fail: they are kept first in tests/build/settings-<address>.json
(on this machine only, never printed), asked back several times, and if the Skyscope still does not take them, the file
stays for --restore to put back (which sends the Skyscope back from the mock too).

It never prints the Skyscope's place. Python's standard library only. Nothing here installs firmware but --install.

- always: the page, the settings (round trip, wrong values refused and nothing changed), status, aircraft, the debug
  switch, unknown paths; the mock's airspace (a Class B, C and two D, three runways): exactly that read near, the
  runways left out far, memory and the loop's longest gap after drawing it, how long it takes to draw; the radar
  without its scope in each named phosphor and a color of its own, and no beam turning then;
- touches (unless --no-touch), through /api/touch and /api/ui: a long press opens the menu; on the radar the
  phosphor's key opens the color picker, and a swatch and Done change it (the menu cancelled after); its arrows step
  a value without applying it; Cancel drops it and Save applies it; the paging arrows scroll; a range typed on its keyboard
  is refused out of reach and shown, not applied, within it; the place's Locate offers the network-based location
  (the mock's town), shown when picked and not applied; the Wi-Fi list finds networks and goes back; another
  appearance rebuilds the menu in its colors; Check asks the update server, and Install takes a second tap (never
  given); the pages' keys at the menu's top, a switch, and the factory reset asking first (never answered yes); the
  tour asked for, a step done by its touch, and ended; a tap on an aircraft opens its card and a second closes it; a tap on the map shows the Skyscope's address; a drag
  up the right edge brightens it; a swipe along the bottom changes the map and one back undoes it; a swipe up opens
  the weather page, whose tabs fill in with the mock's station; the weather radar's scan and its loop;
- --maps: each map in turn, every tile drawn without an error, asked of that map's own server, and memory after;
- --reboot: a restart keeps every setting, and the Skyscope still sent to the mock;
- --sleep: the screen goes off after a minute without a touch, and the touch that wakes it is no tap; with it off,
  the receiver still asked at its pace and nothing else asked for, an exchange no more often than every
  sleep_refresh_s, nothing with sleep_poll unset, and the aircraft at once when it comes on; an alert taken but the
  screen dark and quiet without alert_wake; with it, an emergency turning the screen on with its sound and dark again
  by itself; with alert_awake, a watched aircraft keeping it on while in range, and the screen-off timer waiting for an
  emergency in range;
- --mock: the mock's receiver: the aircraft it lists are the ones the Skyscope keeps, each where it should be on the
  glass; the filters, the most shown and watched aircraft, an aircraft card in both units; 600 aircraft at once; and every
  failure a feed can have (refusals with Retry-After or a quota's end, a pace, a server error, an answer cut short,
  broken JSON, too big, too slow, no answer, no list, a web page, nothing, not found, forbidden), each waited out as
  long as it should be and recovered from; good answers in chunks or redirected; an altitude floor and a shorter
  range; an empty sky (and a card whose aircraft went); an aircraft flying at its speed; odd entries (wrong types,
  duplicates, UTF-8 past a field's length, places off the earth); 4500 aircraft in 600 KB; a receiver that cannot be
  found, then corrected; falling back to an exchange (the mock's) and coming back; and a receiver with no address.
  Then the mock as the update server (the test API's {"source": url}): a release offered with its summary, none when
  it is the one running, an update server that fails (an error, broken JSON, no build for this chip, no download)
  said and got over; and installs that must fail (no image, no answer, cut short, a wrong digest, not an image), each
  said, the firmware running kept and another install possible after it;
- --install IMAGE (with --mock): that firmware (a firmware.ota.bin of a build) installed from the mock: downloaded
  whole, the Skyscope restarted into it with every setting kept;
- --soak (on its own; the other groups are not run): memory sampled for that long, the mock's 80 aircraft of every kind
  circling the test place (so each symbol turns through every heading), two of them watched; failing if it keeps
  falling or the Skyscope restarts; with --churn, the view changed every so many minutes (every map, near and far, dark
  and light), memory compared each time the first of them comes around again, and the records that grow as the
  screen runs (the aircraft symbols' memory among them) checked for staying bounded; with --asleep, the screen off for
  that long after each as long on, its aircraft still coming meanwhile;
- --public: adsb.fi and adsb.lol answer with aircraft; the published release manifest is read and the Skyscope finds the
  same version; the FAA's airspace and runways near, none of the runways far; every map drawn whole without a tile
  error; the weather radar's latest scan and its loop; the weather page, with each tab filled, for KJFK.
"""

import argparse
import json
import math
import re
import socket
import sys
import time
import urllib.error
import urllib.request

MAPS = ["radar", "streets", "osm", "satellite", "topo", "sectional", "ifr_low", "ifr_high"]
HEAP_LEAST = 60_000  # internal RAM free, below which TLS connections start to fail
LARGEST_LEAST = 20_000


# The fingers locked out of the glass while a run goes on (/api/test {"lock_touch_s": N}), so a touch cannot upset it;
# asked again whenever half of it has gone, and over by itself if the run dies.
TOUCH_LOCK_S = 900


class Screen:
    def __init__(self, address: str):
        self.base = "http://" + address.removeprefix("http://").rstrip("/")
        self.locked_at = 0.0  # when touches were last locked out, 0 while they are not

    def lock_touch(self, on: bool) -> bool:
        """Touches on the glass off (on) or back on; true when the Skyscope took it."""
        try:
            ok = self.call("/api/test", {"lock_touch_s": TOUCH_LOCK_S if on else 0}, renew=False)[0] == 200
        except OSError:
            ok = False
        self.locked_at = time.time() if on and ok else 0.0
        return ok

    def call(self, path: str, body=None, timeout: float = 10, renew: bool = True):
        if renew and self.locked_at and time.time() - self.locked_at > TOUCH_LOCK_S / 2:
            self.lock_touch(True)
        data = None if body is None else (body if isinstance(body, bytes) else json.dumps(body).encode())
        request = urllib.request.Request(self.base + path, data=data, method="POST" if data is not None else "GET")
        if data is not None:
            request.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(request, timeout=timeout) as r:
                return r.status, r.headers.get("Content-Type", ""), r.read()
        except urllib.error.HTTPError as e:
            return e.code, e.headers.get("Content-Type", ""), e.read()

    def json(self, path: str, body=None, timeout: float = 10):
        status, _, text = self.call(path, body, timeout)
        return status, json.loads(text) if text else None

    def up(self) -> bool:
        try:
            return self.call("/api/status", timeout=3)[0] == 200
        except OSError:
            return False


class Run:
    def __init__(self):
        self.failed = 0
        self.way = ""  # the way up the glass is, where a run goes through more than one: said with each failure

    def check(self, ok: bool, what: str, detail: str = ""):
        where = f"{self.way}: " if self.way and not ok else ""
        print(("  ok    " if ok else "  FAIL  ") + where + what + (f" ({detail})" if detail and not ok else ""))
        if not ok:
            self.failed += 1
        return ok


class Slept(Exception):
    """This machine slept during a run: what the Skyscope did meanwhile (a feed it could not reach for hours, waited out
    for the longest) says nothing of it."""


def wait_for(condition, seconds: float, every: float = 2):
    end = time.monotonic() + seconds
    last = time.time()
    while time.monotonic() < end:
        if time.time() - last > every + 60:
            raise Slept(f"this machine was asleep for {(time.time() - last) / 60:.0f} minutes")
        last = time.time()
        try:
            value = condition()
            if value:
                return value
        except OSError:
            pass
        time.sleep(every)
    return None


def published_version(manifest: str) -> str:
    with urllib.request.urlopen(manifest, timeout=10) as r:
        return json.loads(r.read())["version"]


def own_manifest(firmware: dict) -> str:
    """The manifest the Skyscope asks, its board's own (/api/firmware's source)."""
    return firmware.get("source", "")


def differing(screen: Screen, original: dict) -> str:
    """The settings that differ from `original`, by name only (never a value: one is the Skyscope's place)."""
    now = screen.json("/api/settings")[1]
    return ", ".join(k for k in original if now.get(k) != original[k])


def test_basics(screen: Screen, run: Run, original: dict):
    print("The page and the API")
    status, kind, page = screen.call("/")
    run.check(status == 200 and kind.startswith("text/html"), "the settings page is served")
    run.check(b"function fw_words" in page and b"function faa_where" in page, "it is this firmware's page")
    run.check(screen.call("/api/nothing")[0] == 404, "an unknown path is 404")

    print("Settings")
    for key in ("lat", "lon", "range_nm", "map", "feed", "timezone", "watch", "airspace"):
        run.check(key in original, f"settings have {key}")
    track = 60 if original.get("track_s") != 60 else 30
    status, changed = screen.json("/api/settings", {"track_s": track})
    run.check(status == 200 and changed["track_s"] == track, "a change is taken")
    run.check(screen.json("/api/settings")[1]["track_s"] == track, "and kept")
    before = screen.json("/api/settings")[1]
    status, answer = screen.json("/api/settings", {"track_s": 30, "range_nm": 9999})
    run.check(status == 400 and answer == {"error": "range_nm"}, "a wrong value is refused and named", str(answer))
    run.check(screen.json("/api/settings")[1] == before, "and nothing of that request is taken")
    status, answer = screen.json("/api/settings", b"not json")
    run.check(status == 400 and answer == {"error": "body"}, "a body that is not JSON is refused")
    status, answer = screen.json("/api/settings", original)
    left = differing(screen, original)
    run.check(status == 200 and not left, "every setting as the Skyscope gave it is taken back",
              f"HTTP {status} {answer}, differing: {left}")

    print("Status")
    status, s = screen.json("/api/status")
    run.check(status == 200, "status answers")
    run.check(s["heap_free"] >= HEAP_LEAST, f"internal RAM free {s['heap_free'] // 1024} KB", f"under {HEAP_LEAST}")
    run.check(s["heap_largest"] >= LARGEST_LEAST, f"largest free block {s['heap_largest'] // 1024} KB")
    run.check(s["psram_free"] > 1_000_000, f"PSRAM free {s['psram_free'] // 1024} KB")
    if "sockets" in s:
        run.check(s["sockets"] <= s["sockets_most"] - 4, f"{s['sockets']} of {s['sockets_most']} sockets open")
    run.check(s.get("wifi_rssi", 0) > -85, f"Wi-Fi {s.get('wifi_rssi')} dBm")
    if s["asleep"]:
        print("  (asleep: frames and the feed are not looked at)")
    else:
        # A still map draws nothing until something on it changes: the loop running is what counts.
        run.check(s["loops_per_s"] > 3, f"the loop runs {s['loops_per_s']} times a second "
                  f"({s['frames_per_s']} frames a second)")
        run.check(s["frame_ms_max"] < 1000, f"longest frame {s['frame_ms_max']} ms")
        fed = wait_for(lambda: (lambda x: x if 0 <= x["feed_age_s"] < 120 else None)(screen.json("/api/status")[1]), 60)
        run.check(fed is not None, "a feed answered within the last two minutes",
                  json.dumps(screen.json("/api/status")[1].get("feeds")))

    print("Aircraft")
    status, a = screen.json("/api/aircraft")
    run.check(status == 200 and isinstance(a.get("aircraft"), list), f"{len(a['aircraft'])} aircraft listed")
    bad = [p for p in a["aircraft"] if not (-90 <= p["lat"] <= 90 and -180 <= p["lon"] <= 180 and p.get("hex"))]
    run.check(not bad, "each has an address and a position", f"{len(bad)} without")

    check_day(screen, run)

    print("Debug switch")
    run.check(screen.json("/api/debug", {"planes": False}) == (200, {"planes": False}), "planes hidden")
    run.check(screen.json("/api/debug", {"planes": True}) == (200, {"planes": True}), "and shown again")
    run.check(screen.json("/api/debug", {"planes": 1})[0] == 400, "a wrong value is refused")


def test_calendar(screen: Screen, run: Run, original: dict):
    """Flights from a calendar (calendar.h): the mock's calendar read, its flight due now followed as the calendar's
    own with its planned times (trip.h), and a follow by hand left alone. Sent to the mock, the Skyscope keeps no
    flight's times in flash (tripbox.cpp), so the last flight it had is back after the run. A Skyscope with a calendar of its own is left out: its address is never sent
    back, so a test could not put it back."""
    import mock_services

    print("Flights from a calendar")
    if original.get("calendar_set"):
        print("  (this Skyscope has a calendar of its own, which a test could not put back: left out)")
        return
    try:
        if screen.json("/api/status")[1].get("big_glass"):
            # With none yet: each view drawn all the same, under where to give the Skyscope one.
            for view, rows in (("day", 1), ("week", 14), ("month", 35)):
                screen.json("/api/settings", {"calendar_panel": view})
                page = wait_for(lambda: (lambda c: c if c and c["view"] == view else None)(
                    screen.json("/api/ui")[1].get("calendar_panel")), 15, 0.5) or {}
                run.check(page.get("rows", 0) >= rows and "No calendar" in page.get("notice", "") and
                          "http://" in page["notice"], f"no calendar: its {view} drawn, and where to add one",
                          str(page))
            screen.json("/api/settings", {"calendar_panel": "off"})
            wait_for(lambda: not screen.json("/api/ui")[1].get("calendar_panel") or None, 20, 0.5)
        status, answer = screen.json("/api/settings", {"calendar_url": mock_services.CALENDAR_URL,
                                                       "calendar_lead_min": 30})
        run.check(status == 200 and answer.get("calendar_set") is True and "calendar_url" not in answer,
                  "the calendar's address is taken, and never sent back")
        calendar = wait_for(lambda: (lambda c: c if c and c.get("read_s", -1) >= 0 else None)(
            screen.json("/api/status")[1].get("calendar")), 30, 1)
        if not run.check(calendar is not None and not calendar["error"], "the calendar is read", str(calendar)):
            return
        flights = [leg["flight"] for leg in calendar["legs"]]
        run.check(flights == mock_services.CALENDAR_FLIGHTS, f"its flights: {', '.join(flights)}")
        run.check(calendar.get("events") == mock_services.CALENDAR_EVENTS and
                  calendar.get("entries") == mock_services.CALENDAR_ENTRIES,
                  f"every event about now kept for its view, a weekly one each week ({calendar.get('entries')})")
        live = wait_for(lambda: (lambda s: s if s.get("follow", {}).get("state") == "live" else None)(
            screen.json("/api/status")[1]), 60, 2)
        run.check(live is not None and live["follow"]["asked"] == mock_services.CALENDAR_FLIGHTS[0],
                  "the flight due now is followed, and found")
        status = screen.json("/api/status")[1]
        run.check(status["calendar"]["following"], "as the calendar's own")
        # Its times (trip.h), with the calendar's planned ones, in the box along the bottom.
        leg, trip = status["calendar"]["legs"][0], status.get("trip") or {}
        run.check(trip.get("asked") == leg["flight"] and trip.get("planned_out") == leg["departs"] and
                  trip.get("planned_in") == leg["arrives"] and trip.get("end") == "flying",
                  "its times, planned as the calendar has them", str(trip))
        run.check(trip.get("box") is True and trip.get("departure", "").startswith("Departure: planned ") and
                  trip.get("arrival", "").startswith("Arrival: planned "), "in the box on the glass",
                  f"{trip.get('departure')} / {trip.get('arrival')}")
        # The mock's aircraft is in the air when found: when it was found stands in for its takeoff.
        trip = wait_for(lambda: (lambda t: t if t and t.get("off") else None)(
            screen.json("/api/status")[1].get("trip")), 15, 1) or {}
        run.check(trip.get("off_found") is True and " flying by " in trip.get("departure", ""),
                  "found flying: when it was found", str(trip.get("departure")))
        # Its page (calpage.cpp): a tap on the status line opens it at today, and its tabs change the view.
        ui = screen.json("/api/ui")[1]
        if ui.get("calendar_panel"):
            run.check(ui.get("status_opens_calendar") is False,
                      "beside the map already: the status line opens no other")
        elif status.get("big_glass"):
            # On a big glass it comes beside the map and goes again, the map laid out anew, with no restart.
            up = status["uptime_s"]
            whole = (ui["width"], ui["height"])
            screen.json("/api/touch", {"gesture": "tap", "x": ui["status_at"]["x"], "y": ui["status_at"]["y"]})
            ui = wait_for(lambda: (lambda u: u if u.get("calendar_panel") else None)(
                screen.json("/api/ui")[1]), 10, 0.5)
            if run.check(ui is not None and (ui["width"], ui["height"]) != whole,
                         "a tap on the status line puts the calendar beside the map"):
                at = ui["calendar_panel"]["close"]
                screen.json("/api/touch", {"gesture": "tap", "x": at["x"], "y": at["y"]})
                ui = wait_for(lambda: (lambda u: u if not u.get("calendar_panel") else None)(
                    screen.json("/api/ui")[1]), 20, 0.5) or {}
                run.check((ui.get("width"), ui.get("height")) == whole, "and its Close gives the map the glass again")
            run.check(screen.json("/api/status")[1]["uptime_s"] >= up, "with no restart")
        elif run.check(ui.get("status_opens_calendar") is True, "a tap on the status line opens the calendar"):
            screen.json("/api/touch", {"gesture": "tap", "x": ui["status_at"]["x"], "y": ui["status_at"]["y"]})
            page = wait_for(lambda: screen.json("/api/ui")[1].get("calendar"), 5, 0.5) or {}
            run.check(page.get("view") == "day" and page.get("title", "").startswith("Today") and
                      page.get("rows", 0) >= 2, "its page, at today, with today's events", str(page))
            for i, view in enumerate(("week", "month")):
                if page.get("tabs"):
                    tab = page["tabs"][i + 1]
                    screen.json("/api/touch", {"gesture": "tap", "x": tab["x"], "y": tab["y"]})
                    page = wait_for(lambda: (lambda c: c if c and c.get("view") == view else None)(
                        screen.json("/api/ui")[1].get("calendar")), 5, 0.5) or page
                run.check(page.get("view") == view, f"its {view}", str(page.get("title")))
            if page.get("close"):
                screen.json("/api/touch", {"gesture": "tap", "x": page["close"]["x"], "y": page["close"]["y"]})
            run.check(wait_for(lambda: not screen.json("/api/ui")[1].get("calendar") or None, 5, 0.5) is not None,
                      "and Close closes it")
        screen.json("/api/settings", {"follow": "N12345"})
        time.sleep(3)
        run.check(screen.json("/api/settings")[1]["follow"] == "N12345", "an aircraft followed by hand is left alone")
        trip = screen.json("/api/status")[1].get("trip") or {}
        run.check(trip.get("asked") == "N12345" and trip.get("planned_out") == 0 and trip.get("box") is True,
                  "another flight followed: its own times, with none planned", str(trip))
        # Stopped by hand: the box goes, and the Last flight key brings it back.
        screen.json("/api/settings", {"follow": ""})
        trip = wait_for(lambda: (lambda t: t if t and t.get("end") == "stopped" else None)(
            screen.json("/api/status")[1].get("trip")), 5, 0.5) or {}
        run.check(trip.get("box") is False and trip.get("key") is True, "stopped: the box gone, the key in its place",
                  str(trip))
    finally:
        screen.json("/api/settings", {"calendar_url": "", "follow": original.get("follow", ""),
                                      "calendar_follow": original.get("calendar_follow", ""),
                                      "calendar_last": original.get("calendar_last", 0),
                                      "calendar_panel": original.get("calendar_panel", "off"),
                                      "calendar_lead_min": original.get("calendar_lead_min", 30)})
        left = wait_for(lambda: not differing(screen, original) or None, 20, 1)
        run.check(left is not None, "every setting put back", differing(screen, original))


def test_firmware(screen: Screen, run: Run):
    print("Firmware")
    status, f = screen.json("/api/firmware")
    run.check(status == 200 and f.get("updates") is True, f"updates built in, running {f.get('version')}")
    if not run.check(bool(own_manifest(f)), "it says which manifest it asks", json.dumps(f)):
        return
    try:
        latest = published_version(own_manifest(f))
    except OSError as e:
        run.check(False, "the published manifest is readable", str(e))
        return
    screen.json("/api/firmware", {"check": True})
    f = wait_for(lambda: (lambda x: x if x.get("known") else None)(screen.json("/api/firmware")[1]), 60)
    run.check(f is not None, "a check reads the update server", json.dumps(screen.json("/api/firmware")[1]))
    if f:
        run.check(f["latest"] == latest, f"it finds the published {latest}", f.get("latest"))
        run.check(f["available"] == (f["version"] != latest), "offered exactly when it differs from the running one")
        run.check(not f.get("error"), "no error", f.get("error"))
    run.check(screen.json("/api/firmware", {"nonsense": True})[0] == 400, "a request that is neither is refused")


# ---------------------------------------------------------------- touches (probe.cpp)


class Glass:
    """The Skyscope's glass through /api/ui and /api/touch."""

    def __init__(self, screen: Screen):
        self.screen = screen

    def ui(self) -> dict:
        return self.screen.json("/api/ui")[1]

    def touch(self, gesture: str, x: int, y: int, **more) -> bool:
        status, answer = self.screen.json("/api/touch", {"gesture": gesture, "x": x, "y": y, **more})
        if status != 200:
            return False
        time.sleep(answer["ms"] / 1000)
        # On a slow loop the Skyscope draws a touch out (touch.h): until it has had all of it, and a loop or two after.
        wait_for(lambda: not self.ui().get("touching"), 15, 0.1)
        time.sleep(0.25)
        return True

    def tap(self, x, y):
        return self.touch("tap", x, y)

    def tap_key(self, key: dict) -> bool:
        return bool(key and key.get("reachable")) and self.tap(key["x"], key["y"])

    def menu(self):
        return self.ui().get("menu")

    def open_menu(self) -> dict:
        ui = self.ui()
        if ui.get("menu"):
            return ui["menu"]
        self.touch("hold", ui["width"] // 2, ui["height"] // 2)
        return wait_for(self.menu, 5, 0.3)

    def close_menu(self, key="cancel"):
        m = self.menu()
        if m:
            self.tap_key(m["keys"][key])
        return wait_for(lambda: not self.menu(), 5, 0.3) is not None

    def row(self, key: str):
        m = self.menu()
        return next((r for r in (m or {}).get("rows", []) if r["key"] == key), None)

    def reach_row(self, key: str, part: str = "on"):
        """The row `key`, scrolled to until its `part` ("back", "on", "edit") is in reach; None where it is not."""
        if not self.scroll_to(lambda m: (self.row(key) or {}).get(part)):
            return None
        return self.row(key)

    def type_in(self, editor: dict, text: str) -> bool:
        """Clears the keyboard's text and types `text` (digits and letters on the page showing), then presses Done."""
        keys = {k["key"]: k for k in editor["keys"]}
        for _ in range(len(editor["text"]) + 1):
            self.tap_key(keys["Del"])
        if not all(c in keys and self.tap_key(keys[c]) for c in text):
            return False
        return self.tap_key(editor["done"])

    def scroll_to(self, reachable) -> dict:
        """Pages down (from the top) until `reachable(menu)` gives something a finger reaches; that, or None."""
        m = self.menu()
        while m and m["scroll_y"] > 0:
            self.tap_key(m["keys"]["up"])
            m = self.menu()
        for _ in range(40):  # the whole menu, a page at a time
            found = reachable(m)
            if found and found.get("reachable"):
                return found
            before = m["scroll_y"]
            self.tap_key(m["keys"]["down"])
            m = self.menu()
            if m["scroll_y"] == before:
                return None
        return None

    def clear_spot(self, ui: dict):
        """A spot on the map with no aircraft within reach, away from the status line and the brightness strip."""
        w, h = ui["width"], ui["height"]
        best, far = None, 0
        for gx in range(1, 8):
            for gy in range(2, 10):
                x, y = int(w * gx / 10), int(h * gy / 11)
                d = min((math.hypot(x - p["x"], y - p["y"]) for p in ui["planes"]), default=1e9)
                if d > far:
                    best, far = (x, y), d
        return best if far > 70 else None


def test_touch(screen: Screen, run: Run, original: dict, server=None):
    glass = Glass(screen)
    status, ui = screen.json("/api/ui")
    if status == 404:
        print("Touches: this firmware has no test API (test_api: false)")
        return
    print("Touches")
    if ui.get("asleep"):
        glass.tap(ui["width"] // 2, ui["height"] // 2)  # wakes it
        time.sleep(1.5)
    if ui.get("menu"):
        glass.close_menu()

    # The menu: opened by a long press, a step shown but not applied, Cancel drops it.
    m = glass.open_menu()
    if not run.check(m is not None, "a long press on the map opens the menu"):
        return
    run.check(all(m["keys"][k]["reachable"] for k in ("cancel", "save", "up", "down")), "Cancel, Save and the arrows")
    row = glass.reach_row("range_nm")
    was = row["value"]
    glass.tap_key(row["on"])
    row = glass.row("range_nm")
    run.check(row["value"] != was and row["pending"], f"an arrow steps the range ({was} to {row['value']}), marked")
    run.check(screen.json("/api/settings")[1]["range_nm"] == original["range_nm"], "but does not apply it")
    stepped = row["value"]
    glass.tap_key(row["back"])
    # Back from where it stepped to: to where it was, or (a range between the steps) to the step below it.
    back = glass.row("range_nm")["value"]
    nm = lambda v: int(v.split()[0])
    run.check(back == was and not glass.row("range_nm")["pending"] or nm(back) < nm(was),
              f"and back ({stepped} to {back})")
    glass.tap_key(glass.row("range_nm")["on"])
    run.check(glass.close_menu("cancel"), "Cancel closes the menu")
    run.check(not differing(screen, original), "and nothing it showed is applied", differing(screen, original))

    # Save applies what the menu shows.
    glass.open_menu()
    before = glass.reach_row("range_nm")["value"]
    glass.tap_key(glass.row("range_nm")["on"])
    shown = glass.row("range_nm")["value"]
    run.check(shown != before, f"the range steps again ({before} to {shown})")
    run.check(glass.close_menu("save"), "Save closes the menu")
    applied = screen.json("/api/settings")[1]["range_nm"]
    run.check(shown == f"{applied} NM", f"and applies the range it showed ({shown})", f"{applied} NM applied")
    screen.json("/api/settings", {"range_nm": original["range_nm"]})

    # The keyboard: a range typed, refused beyond what the settings take, shown with its unit and not yet applied.
    glass.open_menu()
    row = glass.reach_row("range_nm", "edit")
    if run.check(row is not None, "the range has a field to type in"):
        glass.tap_key(row["edit"])
        editor = wait_for(lambda: (glass.menu() or {}).get("editor"), 5, 0.3)
        if run.check(editor is not None, "a tap on it opens the keyboard"):
            glass.type_in(editor, "9999")
            editor = wait_for(lambda: (glass.menu() or {}).get("editor"), 2, 0.3)
            run.check(editor is not None and editor["refused"], "9999 NM is refused, and the keyboard stays")
            if editor:
                glass.type_in(editor, "12")
            run.check(wait_for(lambda: not (glass.menu() or {}).get("editor"), 5, 0.3) is not None, "Done closes it")
            row = glass.row("range_nm")
            run.check(row["value"] == "12 NM" and row["pending"], f"and the range shows what was typed ({row['value']})")
    run.check(glass.close_menu("cancel"), "Cancel closes the menu")
    run.check(not differing(screen, original), "and what was typed is not applied", differing(screen, original))

    # The place's Locate: where the Skyscope is, the mock's town for its internet address (and on a Skyscope with a radio,
    # perhaps where its aircraft put it, which is never printed: it is the Skyscope's place). One picked shows in the menu
    # by its town, not applied; Cancel drops it.
    glass.open_menu()
    row = glass.reach_row("place", "edit")
    if run.check(row is not None, "the place has a field to search from"):
        since = time.time()
        glass.tap_key(row["edit"])
        editor = wait_for(lambda: (glass.menu() or {}).get("editor"), 5, 0.3)
        if run.check(editor is not None and editor.get("locate"), "a tap on it opens the keyboard, with Locate"):
            glass.tap_key(editor["locate"])
            done = lambda: (lambda p: p if p and not p["line"].startswith("Looking") else None)(
                (glass.menu() or {}).get("picker"))
            picker = wait_for(done, 20, 0.5)
            names = [i["name"] for i in picker["items"]] if picker else []
            run.check("Network-based location" in names, "Locate offers the network-based location",
                      f"{len(names)} found")
            if server:
                asked = [r for r in server.feed.log(since) if r[3] == "ip-place"]
                run.check(len(asked) == 1, f"asking freeipapi.com once ({len(asked)})")
            town = next((i for i in picker["items"] if i["name"] == "Network-based location"), None) if picker else None
            if town:
                glass.tap_key(town)
                row = wait_for(lambda: (lambda m: glass.row("place") if m and not m.get("picker") else None)(
                    glass.menu()), 5, 0.3)
                run.check(row is not None and row["value"] == "Testville" and row["pending"],
                          "a tap on it shows its town as the place, not yet applied")
    run.check(glass.close_menu("cancel"), "Cancel closes the menu")
    run.check(not differing(screen, original), "and the place picked is not applied", differing(screen, original))

    # The Wi-Fi list: the networks in reach and Other network; Back goes back to the menu. Nothing is joined, and no
    # network's name is printed.
    glass.open_menu()
    wifi = glass.scroll_to(lambda m: m["keys"].get("wifi"))
    if run.check(wifi is not None, "the menu has the Wi-Fi network"):
        glass.tap_key(wifi)
        picker = wait_for(lambda: (glass.menu() or {}).get("picker"), 5, 0.3)
        if run.check(picker is not None, "a tap on it lists the networks"):
            listed = wait_for(lambda: (lambda p: p if p and len(p["items"]) > 1 else None)(glass.menu().get("picker")), 15, 1)
            run.check(listed is not None, f"a scan finds networks ({len(listed['items']) - 1 if listed else 0})")
            run.check(glass.menu()["picker"]["items"][-1]["name"] == "Other network", "and offers one by its name")
            # The networks the Skyscope knows come first, numbered; with one there is nothing to move or forget.
            known = screen.json("/api/networks")[1].get("networks", [])
            first = glass.menu()["picker"]["items"][0]
            run.check(len(known) >= 1 and first["name"].startswith("1. "), f"the known networks first ({len(known)})")
            if len(known) == 1:
                run.check(not first.get("keys"), "one alone, with no keys to move or forget it")
            # A second, made up (it is never in reach, and goes again before the end): keys to move it and forget it,
            # Forget taking a second tap. Nothing restarts, and the Skyscope's own network stays first.
            fake = "skyscope-test-nowhere"
            screen.json("/api/networks", {"join": {"name": fake, "password": "not-a-real-one"}})
            time.sleep(0.5)
            screen.json("/api/networks", {"move": [0, 1]})
            time.sleep(0.5)
            glass.tap_key(glass.menu()["picker"]["back"])
            time.sleep(0.5)
            glass.tap_key(glass.menu()["keys"]["wifi"])
            picker = wait_for(lambda: (glass.menu() or {}).get("picker"), 5, 0.3)
            items = picker["items"] if picker else []
            row = next((i for i in items if i["name"].endswith(fake)), None)
            run.check(row is not None and row["name"].startswith("2. ") and len(row.get("keys", [])) == 2,
                      "a second known network, with keys up and Forget")
            if row:
                # The second tap within Forget's 6 s, as a finger gives it: nothing waited for between the two but
                # the first tap itself, and the menu once (a slow Skyscope answers it slowly).
                first = time.monotonic()
                glass.tap_key(row["keys"][-1])
                still = fake in screen.json("/api/networks")[1]["networks"]
                row = next((i for i in glass.menu()["picker"]["items"] if i["name"].endswith(fake)), None)
                run.check(still and row is not None, "Forget asks for a second tap")
                if row:
                    glass.tap_key(row["keys"][-1])
                    print(f"        (the second tap {time.monotonic() - first:.1f} s after the first)")
            # Forgotten on the loop, which a slow frame holds up a moment.
            gone = wait_for(lambda: fake not in screen.json("/api/networks")[1]["networks"], 5, 0.3) is not None
            run.check(gone, "and forgets it at the second")
            if not gone:
                names = screen.json("/api/networks")[1]["networks"]
                screen.json("/api/networks", {"forget": names.index(fake)})
            glass.tap_key(glass.menu()["picker"]["back"])
            gone = wait_for(lambda: (lambda m: m if m and not m.get("picker") else None)(glass.menu()), 5, 0.3)
            run.check(gone is not None, "Back goes back to the menu")
    run.check(glass.close_menu("cancel"), "Cancel closes the menu")

    # The paging arrows, and the menu rebuilt in another appearance's colors.
    m = glass.open_menu()
    glass.tap_key(m["keys"]["down"])
    lower = glass.menu()["scroll_y"]
    run.check(lower > 0, f"the down arrow scrolls the list ({lower} px)")
    glass.tap_key(glass.menu()["keys"]["up"])
    run.check(glass.menu()["scroll_y"] < lower, "and the up arrow back")
    theme = glass.reach_row("theme")
    if theme and theme["shown"]:
        was = theme["value"]
        glass.tap_key(theme["on"])
        time.sleep(0.5)  # rebuilt after the event
        theme = glass.row("theme")
        run.check(glass.menu() is not None and theme["value"] != was, f"the appearance steps ({was} to {theme['value']})")
        run.check(glass.menu()["keys"]["save"]["reachable"], "and the menu, rebuilt in its colors, still works")

    # The firmware: Check asks the server; Install wants a second tap, which is never given here.
    check = glass.scroll_to(lambda m: m["keys"].get("check"))
    if check is None:
        print("  (no firmware part: built without updates)")
    else:
        glass.tap_key(check)
        answered = wait_for(lambda: (lambda f: f if f and f != "Checking..." else None)(glass.menu().get("firmware")), 25, 1)
        run.check(answered is not None, f"Check is answered: {answered}")
        install = glass.menu()["keys"].get("install")
        if glass.menu().get("install"):
            install = glass.scroll_to(lambda m: m["keys"].get("install"))
            glass.tap_key(install)
            run.check(glass.menu().get("install") == "Tap again to install", "Install asks for a second tap")
            time.sleep(5)
            run.check(glass.menu().get("install", "").startswith("Install "), "and forgets it after a while")
        else:
            print("  (nothing to install: Install is not offered, as it should not be)")
    run.check(glass.close_menu("cancel"), "the menu closes")
    run.check(not differing(screen, original), "with nothing applied", differing(screen, original))
    test_menu_keys(screen, run, glass, original)
    test_tour(screen, run, glass)

    # An aircraft card. One the feed drops as it is tapped (out of range, no longer heard) takes its card with it: then
    # another, a few times.
    for _ in range(3):
        ui = glass.ui()
        planes = [p for p in ui["planes"] if 40 < p["x"] < ui["width"] - 80 and 60 < p["y"] < ui["height"] - 40]
        if not planes:
            break
        p = planes[0]
        glass.tap(p["x"], p["y"])
        ui = glass.ui()
        if ui.get("card") or any(q["id"] == p["id"] for q in ui["planes"]):
            break
        if ui["picked"]:
            glass.tap(*glass.clear_spot(ui) or (10, 10))  # let go of the aircraft gone
    if planes:
        run.check(bool(ui.get("card")) and ui["picked"] != "", "a tap on an aircraft opens its card")
        glass.tap(p["x"], p["y"]) if ui["picked"] == p["id"] else glass.tap(*glass.clear_spot(ui) or (10, 10))
        run.check(not glass.ui().get("card"), "and a second tap closes it")
    else:
        print("  (no aircraft on the glass to tap)")

    # The Skyscope's address, at a tap on the map away from the aircraft.
    ui = glass.ui()
    spot = glass.clear_spot(ui)
    if spot:
        # A tap turns the address on or off: one already shown is let go first (it goes by itself in 6 s).
        wait_for(lambda: "http://" not in glass.ui()["status"], 10, 0.5)
        glass.tap(*spot)
        run.check(wait_for(lambda: "http://" in glass.ui()["status"], 2, 0.2) is not None,
                  "a tap on the map shows the Skyscope's address")
        glass.tap(*spot)
    else:
        print("  (no clear spot on the map for a tap)")

    # The brightness strip: a drag up the right edge brightens the screen.
    start = screen.json("/api/settings")[1]["brightness"]
    screen.json("/api/settings", {"brightness": 20})
    time.sleep(0.5)
    w, h = ui["width"], ui["height"]
    screen.json("/api/touch", {"gesture": "drag", "x": w - 8, "y": int(h * 0.8), "x1": w - 8, "y1": int(h * 0.3), "ms": 900})
    time.sleep(0.6)
    level = glass.ui().get("level")
    wait_for(lambda: not glass.ui().get("touching"), 15, 0.2)  # lifted (it starts at the Skyscope's next frame)
    time.sleep(0.5)
    after = screen.json("/api/settings")[1]["brightness"]
    run.check(level is not None, f"the level shows while it is dragged ({level})")
    run.check(after > 20, f"and the drag up brightens it (20% to {after}%)")
    screen.json("/api/settings", {"brightness": start})

    # The volume strip, on a Skyscope with a speaker: a drag down the left edge turns it down, and the sound request
    # plays (heard or not, it is taken); without a speaker there is no sound to ask for.
    if screen.json("/api/status")[1].get("speaker"):
        start = screen.json("/api/settings")[1]["volume"]
        screen.json("/api/settings", {"volume": 60})
        time.sleep(0.5)
        screen.json("/api/touch", {"gesture": "drag", "x": 8, "y": int(h * 0.4), "x1": 8, "y1": int(h * 0.7), "ms": 900})
        time.sleep(0.6)
        level = glass.ui().get("level")
        wait_for(lambda: not glass.ui().get("touching"), 15, 0.2)
        time.sleep(0.5)
        after = screen.json("/api/settings")[1]["volume"]
        run.check(level is not None, f"the volume shows while it is dragged ({level})")
        run.check(after < 60, f"and the drag down turns it down (60% to {after}%)")
        screen.json("/api/settings", {"volume": start})
        run.check(screen.json("/api/sound", {"cue": "level"})[0] == 200, "a sound is played when asked for")
        run.check(screen.json("/api/sound", {"cue": "nope"})[0] == 400, "and one it does not know is refused")
    else:
        run.check(screen.json("/api/sound", {"cue": "level"})[0] == 404, "no sound without a speaker")

    # The strip along the bottom: a swipe to the left shows the next map's name at once and changes the map once the
    # swipes stop; one to the right goes back. The map is put back as it was whichever way it goes.
    was = screen.json("/api/settings")[1]["map"]
    y = h - 15
    swipe = lambda x0, x1: screen.json("/api/touch", {"gesture": "drag", "x": x0, "y": y, "x1": x1, "y1": y, "ms": 400})
    swipe(int(w * 0.6), int(w * 0.25))
    named = wait_for(lambda: glass.ui().get("swipe"), 3, 0.2)
    run.check(named is not None, f"a swipe along the bottom names the next map ({named})")
    run.check(screen.json("/api/settings")[1]["map"] == was, "and does not change it yet")
    swiped = wait_for(lambda: (lambda m: m if m != was else None)(screen.json("/api/settings")[1]["map"]), 6, 0.5)
    run.check(swiped is not None, f"then changes it ({was} to {swiped})")
    run.check(wait_for(lambda: not glass.ui().get("swipe"), 3, 0.3) is not None, "and the name goes")
    swipe(int(w * 0.25), int(w * 0.6))
    back = wait_for(lambda: (lambda m: m if m == was else None)(screen.json("/api/settings")[1]["map"]), 8, 0.5)
    run.check(back is not None, f"a swipe the other way goes back ({was})")
    screen.json("/api/settings", {"map": was})

    test_weather(screen, run, glass, "KTST" if server else "")
    test_radar_overlay(screen, run)


def test_menu_keys(screen: Screen, run: Run, glass: Glass, original: dict):
    """The menu's parts that are no row of arrows: the pages' keys at its top, a switch, and the question asked before
    a factory reset, which is never answered yes here."""
    m = glass.open_menu()
    if not run.check(m is not None and all(m["keys"].get(k, {}).get("reachable") for k in ("weather", "today")),
                     "the menu begins with the pages' keys"):
        glass.close_menu()
        return
    glass.tap_key(m["keys"]["today"])
    page = wait_for(lambda: glass.ui().get("today"), 3, 0.3)
    if run.check(page is not None, "Today's aircraft opens the day's tally"):
        glass.tap_key(page["close"])
        back = wait_for(lambda: "today" not in glass.ui() and glass.menu(), 3, 0.3)
        run.check(back is not None, "and Close goes back to the menu")
    row = glass.reach_row("rings")
    if run.check(row is not None and row.get("switch"), "a setting that is on or off has a switch"):
        was = row["value"]
        glass.tap_key(row["on"])
        row = glass.row("rings")
        run.check(row["value"] != was and row["pending"], f"a tap turns it over ({was} to {row['value']}), marked")
        glass.tap_key(row["on"])
        row = glass.row("rings")
        run.check(row["value"] == was and not row["pending"], "and another turns it back")
    # The radar's phosphor: a key showing its color, which opens the picker; a swatch and Done change it, marked.
    if glass.row("map")["value"] == "Radar":
        row = glass.reach_row("tint", "edit")
        if run.check(row is not None, "the radar's phosphor has a key of its own"):
            was = row["value"]
            glass.tap_key(row["edit"])
            pick = wait_for(lambda: (glass.menu() or {}).get("color"), 3, 0.3)
            if run.check(pick is not None and len(pick["sliders"]) == 3, "which opens the color picker"):
                other = "violet" if was != "Violet" else "amber"
                glass.tap_key(pick["swatches"][other])
                glass.tap_key(glass.menu()["color"]["done"])
                gone = wait_for(lambda: (lambda m: m if m and not m.get("color") else None)(glass.menu()), 3, 0.3)
                row = glass.row("tint")
                run.check(gone is not None and row["value"] == other.title() and row["pending"],
                          f"a swatch and Done change it ({was} to {row['value']}), marked")
    reset = glass.scroll_to(lambda m: m["keys"].get("reset"))
    if run.check(reset is not None, "the menu has the factory reset"):
        glass.tap_key(reset)
        ask = wait_for(lambda: (glass.menu() or {}).get("ask"), 3, 0.3)
        if run.check(ask is not None and ask["yes_label"] == "Erase everything", "which asks first"):
            time.sleep(1)  # its keys take no tap in their first moment
            glass.tap_key(ask["no"])
            gone = wait_for(lambda: (lambda m: m if m and not m.get("ask") else None)(glass.menu()), 3, 0.3)
            run.check(gone is not None, "and Cancel goes back to the menu")
            if gone is None:
                # Never left up: a later touch could land on its other key. A restart puts it away.
                screen.json("/api/reboot", {})
                wait_for(lambda: not screen.up(), 15, 1)
                wait_for(screen.up, 90)
                time.sleep(8)
        run.check(not glass.ui().get("resetting"), "with nothing erased")
    glass.close_menu("cancel")
    run.check(not differing(screen, original), "and nothing applied", differing(screen, original))


def test_tour(screen: Screen, run: Run, glass: Glass):
    """The tour: asked for, its card comes up over the map; its key goes on without a step's touch, a touch made is
    seen and the tour goes on by itself, and End tour ends it. It is off again after, pass or fail."""
    def card(step=None):
        # Up, and laid out: asked at once, its keys have no place on the glass yet, and a tap on one would touch nothing.
        t = glass.ui().get("tour")
        return t if t and (step is None or t["step"] == step) and t["next"].get("reachable") else None

    screen.json("/api/settings", {"tour": True})
    try:
        t = wait_for(lambda: card("welcome"), 5, 0.3)
        if not run.check(t is not None and t["shown"], "asked for, the tour's card comes up over the map"):
            return
        glass.tap_key(t["next"])
        t = wait_for(lambda: card("plane"), 3, 0.3)
        if not run.check(t is not None, "Start goes to its first touch"):
            return
        glass.tap_key(t["next"])
        t = wait_for(lambda: card("address"), 3, 0.3)
        if not run.check(t is not None and not t["done"], "Next goes on without the touch"):
            return
        # A tap on the map below the card and its keys, away from the aircraft: the touch this step waits for.
        ui = glass.ui()
        spots = [(int(ui["width"] * gx / 10), y) for gx in range(2, 8)
                 for y in range(t["next"]["y"] + 70, ui["height"] - 60, 30)]
        clear = [p for p in spots if all(math.hypot(p[0] - q["x"], p[1] - q["y"]) > 70 for q in ui["planes"])]
        if clear:
            wait_for(lambda: "http://" not in glass.ui()["status"], 10, 0.5)
            glass.tap(*clear[0])
            seen = wait_for(lambda: (lambda t: t if t and (t["done"] or t["step"] != "address") else None)(card()), 3, 0.2)
            run.check(seen is not None, "a step's touch is seen (a tap on the map)")
            run.check(wait_for(lambda: card("brightness"), 12, 0.5) is not None, "and the tour goes on by itself")
        else:
            print("  (no clear spot under the tour's card for a tap)")
        t = card()
        if run.check(t is not None and t.get("end"), "every step can end the tour"):
            glass.tap_key(t["end"])
            run.check(wait_for(lambda: "tour" not in glass.ui(), 3, 0.3) is not None, "End tour puts its card away")
            run.check(screen.json("/api/settings")[1]["tour"] is False, "and it is not shown again unasked")
    finally:
        screen.json("/api/settings", {"tour": False})
        wait_for(lambda: "tour" not in glass.ui(), 5, 0.5)
        wait_for(lambda: "http://" not in glass.ui()["status"], 10, 0.5)


def test_weather(screen: Screen, run: Run, glass: Glass, station: str = ""):
    """The weather page: a swipe up from the strip opens it; it fills in, a tab at a time, and Close closes it. Nothing
    of what it says is printed (the station would give the place away): only its shape, and whether it names
    `station` (the mock's, or the test place's)."""
    ui = glass.ui()
    w, y = ui["width"], ui["height"] - 15
    if ui.get("asleep"):
        glass.tap(w // 2, ui["height"] // 2)
        time.sleep(1.5)
    screen.json("/api/touch", {"gesture": "drag", "x": w // 2, "y": y, "x1": w // 2 + 10, "y1": y - 150, "ms": 400})
    page = wait_for(lambda: glass.ui().get("weather"), 3, 0.3)
    if run.check(page is not None, "a swipe up from the bottom opens the weather page"):
        filled = wait_for(lambda: (lambda p: p if p and "Asking" not in p["line"] else None)(glass.ui().get("weather")), 45, 1)
        run.check(filled is not None, "and it is answered")
        tabs = (filled or page)["tabs"]
        counts, named = [], False
        for t in range(len(tabs)):
            glass.tap_key(tabs[t])
            time.sleep(0.5)
            shown = glass.ui()["weather"]
            counts.append(len(shown["lines"]))
            named = named or any(station and station in str(line) for line in [shown["line"], *shown["lines"]])
        run.check(len(counts) == 4 and all(counts), f"each of its four tabs shows something ({counts} lines)")
        if station:
            run.check(named, f"and it is {station}'s weather")
        glass.tap_key(glass.ui()["weather"]["close"])
        run.check(wait_for(lambda: "weather" not in glass.ui(), 3, 0.3) is not None, "and Close closes it")


def test_radar_overlay(screen: Screen, run: Run):
    """The weather radar over a map of tiles: a scan drawn, and the loop going through the last hour's; put back after."""
    settings = screen.json("/api/settings")[1]
    radar_was = {k: settings[k] for k in ("radar_overlay", "radar_loop", "map")}
    screen.json("/api/settings", {"map": "streets" if settings["map"] == "radar" else settings["map"],
                                  "radar_overlay": True, "radar_loop": False})
    scan = wait_for(lambda: screen.json("/api/status")[1].get("radar_scan") or None, 30, 1)
    run.check(scan is not None, "the radar's latest scan over the map")
    screen.json("/api/settings", {"radar_loop": True})
    seen = set()
    end = time.time() + 90
    while time.time() < end and len(seen) < 3:
        seen.add(screen.json("/api/status")[1].get("radar_scan"))
        time.sleep(1)
    run.check(len(seen) >= 3, f"and its loop goes through the scans ({len(seen)} seen)")
    screen.json("/api/settings", radar_was)
    run.check(wait_for(lambda: not screen.json("/api/status")[1].get("radar_scan"), 10, 1) is not None,
              "and goes when it is switched off")


def test_sleep(screen: Screen, run: Run, original: dict):
    print("Screen off")
    glass = Glass(screen)
    screen.json("/api/settings", {"sleep_min": 1})
    asleep = wait_for(lambda: glass.ui().get("asleep"), 100, 3)
    run.check(asleep is not None, "off after a minute without a touch")
    if asleep:
        ui = glass.ui()
        spot = glass.clear_spot(ui) or (ui["width"] // 2, ui["height"] // 2)
        glass.tap(*spot)
        woke = wait_for(lambda: not glass.ui().get("asleep"), 5, 0.3)
        run.check(woke is not None, "a tap turns it on")
        ui = glass.ui()
        run.check("http://" not in ui["status"] and not ui.get("card"), "and the tap that woke it does nothing else")
    screen.json("/api/settings", {"sleep_min": original["sleep_min"]})


# The settings test_asleep changes, as a new Skyscope has them.
ASLEEP_KEYS = ("feed", "fallback", "refresh_s", "sleep_min", "bedtime", "sleep_poll", "sleep_refresh_s", "alert_wake",
               "alert_awake", "watch", "volume", "sound_watched", "sound_emergency")


def is_feed(request) -> bool:
    """A request for aircraft: of the mock's receiver, or of an exchange it stands in for."""
    path = request[1]
    return path.split("?")[0].endswith("aircraft.json") or path.startswith(("/opendata.adsb.fi/", "/api.adsb.lol/v2/"))


def screen_off(screen: Screen, off: bool = True) -> bool:
    """The screen off (or on) through the test API, and true once /api/ui says so."""
    if screen.call("/api/test", {"screen_off": off})[0] != 200:
        return False
    return wait_for(lambda: screen.json("/api/ui")[1].get("asleep") == off, 10, 0.5) is not None


def test_asleep(screen: Screen, run: Run, original: dict, server):
    """With the screen off: the aircraft still asked for (an exchange at its slower pace, the receiver at its own),
    nothing else asked, none with the setting off, at once again when it comes on; an alert turning it on only where
    asked, with its sound, and dark again after; and a watched aircraft in range keeping it on."""
    print("Screen off: the aircraft and alerts")
    speaker = bool(screen.json("/api/status")[1].get("speaker"))
    ui = lambda: screen.json("/api/ui")[1]  # noqa: E731
    base = {"feed": "receiver", "fallback": False, "refresh_s": 5, "sleep_min": 0, "bedtime": False,
            "sleep_poll": True, "sleep_refresh_s": 20, "alert_wake": False, "alert_awake": False,
            "watch": [{"id": "N99SLP", "color": "blue"}], "volume": 10, "sound_watched": True,
            "sound_emergency": True}
    try:
        server.feed.set(scenario="fixed")
        if not run.check(screen.json("/api/settings", base)[0] == 200, "the settings for it taken"):
            return
        # The receiver keeps its pace, and nothing but the aircraft is asked for.
        if not run.check(screen_off(screen), "the screen off (the test API)"):
            return
        since = time.time() + 2
        time.sleep(32)
        log = server.feed.log(since)
        planes = [r for r in log if is_feed(r)]
        # (The update server may be asked at any time: it is no fetch of the map's.)
        others = sorted({r[1].split("?")[0][:40] for r in log if not is_feed(r) and ".github.io" not in r[1]})
        run.check(len(planes) >= 4, f"the receiver still asked at its pace: {len(planes)} in 30 s")
        run.check(not others, "and nothing else asked for", ", ".join(others))
        run.check(ui().get("asleep"), "still off")

        # An exchange no more often than every sleep_refresh_s.
        screen.json("/api/settings", {"feed": "adsb_fi"})
        since = time.time() + 3
        time.sleep(68)
        asked = [r[0] for r in server.feed.log(since) if r[1].startswith("/opendata.adsb.fi/")]
        gaps = [b - a for a, b in zip(asked, asked[1:])]
        run.check(2 <= len(asked) <= 5 and all(g >= 18 for g in gaps),
                  f"adsb.fi asked every 20 s: {len(asked)} in 65 s", f"gaps {[round(g) for g in gaps]}")
        # On again: asked at once, not at the slower pace.
        at = time.time()
        run.check(screen_off(screen, False), "the screen on again")
        quick = wait_for(lambda: any(r[1].startswith("/opendata.adsb.fi/") for r in server.feed.log(at)), 8, 0.5)
        run.check(quick is not None, "and the aircraft asked for at once")
        screen.json("/api/settings", {"feed": "receiver"})

        # Off with the aircraft off: nothing asked.
        screen.json("/api/settings", {"sleep_poll": False})
        screen_off(screen)
        since = time.time() + 2
        time.sleep(20)
        planes = [r for r in server.feed.log(since) if is_feed(r)]
        run.check(not planes, "with Track aircraft while off unset, none asked", f"{len(planes)} asked")
        screen.json("/api/settings", {"sleep_poll": True})

        # An alert with Wake on alerts unset: told (Home Assistant hears of it), the screen dark and quiet.
        before = ui()
        server.feed.set(scenario="watched")
        told = wait_for(lambda: (lambda u: u if u.get("alerts", 0) > before.get("alerts", 0) else None)(ui()), 20, 1)
        run.check(told is not None, "a watched aircraft's alert taken with the screen off")
        time.sleep(3)
        now = ui()
        run.check(now.get("asleep"), "and the screen stays off")
        if speaker:
            run.check(now.get("cues", 0) == before.get("cues", 0), "and quiet", f"played {now.get('cue')}")

        # Wake on alerts: an emergency turns it on, with its sound; untouched, dark again some 20 s later.
        server.feed.set(scenario="empty")
        screen.json("/api/settings", {"alert_wake": True})
        time.sleep(8)
        before = ui()
        server.feed.set(scenario="squawk")
        woke = wait_for(lambda: (lambda u: u if not u.get("asleep") else None)(ui()), 20, 0.5)
        if run.check(woke is not None, "an emergency turns the screen on"):
            run.check(woke.get("woken_by_alert"), "woken by the alert")
            run.check("7700" in (woke.get("alert") or {}).get("text", ""), "and shows it along the top",
                      str(woke.get("alert")))
            if speaker:
                run.check(woke.get("cues", 0) > before.get("cues", 0) and woke.get("cue") == "distress",
                          "with the distress sound", f"cue {woke.get('cue')}")
            dark = wait_for(lambda: ui().get("asleep"), 45, 1)
            run.check(dark is not None, "and goes dark again by itself")

        # On for alerts: a watched aircraft turns it on and keeps it on while it is in range; dark once it has gone.
        server.feed.set(scenario="empty")
        screen.json("/api/settings", {"alert_awake": True})
        time.sleep(8)
        server.feed.set(scenario="watched")
        woke = wait_for(lambda: not ui().get("asleep"), 20, 0.5)
        if run.check(woke is not None, "a watched aircraft turns it on"):
            time.sleep(35)
            run.check(not ui().get("asleep"), "and keeps it on while it is in range")
            server.feed.set(scenario="empty")
            run.check(wait_for(lambda: ui().get("asleep"), 25, 1) is not None, "dark once it has gone")

        # On for alerts holds the screen-off timer: a watched aircraft in range, a minute and more without a touch.
        screen.json("/api/settings", {"alert_wake": False, "sleep_min": 1})
        server.feed.set(scenario="fixed")  # N12345 is not watched here, but a 7700 is in range
        screen_off(screen, False)
        time.sleep(80)
        run.check(not ui().get("asleep"), "the screen-off timer waits while an emergency is in range")
        server.feed.set(scenario="empty")
        run.check(wait_for(lambda: ui().get("asleep"), 25, 1) is not None, "and turns it off once the aircraft has gone")
    finally:
        server.feed.set(scenario="fixed")
        screen.json("/api/settings", {k: original[k] for k in ASLEEP_KEYS if k in original})
        screen_off(screen, False)


# ---------------------------------------------------------------- a mock receiver (mock_feed.py)

TEST_PLACE = {"lat": 40.6413, "lon": -73.7781}  # New York JFK: the Skyscope's own place is never used or shown


def own_address_toward(device: str) -> str:
    """This machine's address on the network the screen is on."""
    host = device.removeprefix("http://").split("/")[0].split(":")[0]
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect((host, 80))
        return s.getsockname()[0]


def check_day(screen: Screen, run: Run):
    """The day's tally, its log and the metrics, with the fixed aircraft in range: each name as the feed gave it, and the
    Skyscope still up after each. The names once pointed at memory freed before the reply was written, and the log's
    download ran the web server's task out of stack and restarted the P4."""
    print("The day's tally, the log and the metrics")

    def clean(name) -> bool:
        return isinstance(name, str) and len(name) <= 40 and name.isprintable() and not set(name) & set('{}')

    up = screen.json("/api/status")[1]["uptime_s"]
    # The C172 10 NM south (mock_feed.FIXED), with its operator's name cut to the 40 letters the Skyscope keeps. Waited
    # for in the log, not the day's top lists: an aircraft is counted once a day, so on a Skyscope that has been out in the
    # world the club's one sighting can sit below a dozen real operators and never be listed.
    c172_visit = wait_for(lambda: next((v for v in screen.json("/api/log?format=json")[1]["visits"]
                                        if v["hex"] == "a00003" and v["operator"].startswith("A FLYING CLUB")), None),
                          30, 2)
    if not run.check(c172_visit is not None, "the day counts the fixed aircraft's types and operators"):
        return
    stats = screen.json("/api/stats")[1]
    run.check(len(stats["operators"]) >= 12 or any(o["name"].startswith("A FLYING CLUB") for o in stats["operators"]),
              "the club among the operators (or the list full of more common ones)")
    for _ in range(3):  # what a freed list held changes from one reply to the next
        status, kind, raw = screen.call("/api/stats")
        try:
            j = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, ValueError) as e:
            run.check(False, "/api/stats is good JSON", str(e))
            return
        names = [c["name"] for key in ("types", "operators") for c in j[key]]
        names += [j[k]["name"] for k in ("closest_nm", "highest_ft", "fastest_kt") if k in j]
        bad = [n for n in names if not clean(n)]
        if not run.check(not bad, f"/api/stats: {len(names)} names, each as the feed gave it", repr(bad[:3])):
            break
    run.check(len(j["types"]) >= 12 or "C172" in [c["name"] for c in j["types"]],
              "the C172 among the types (or the list full of more common ones)")

    status, kind, raw = screen.call("/api/log")
    lines = raw.decode("utf-8", "replace").splitlines()
    run.check(status == 200 and kind.startswith("text/csv") and lines and lines[0].startswith("first,last,hex"),
              f"the log as CSV ({len(lines) - 1} visits)", f"HTTP {status} {kind}")
    rows = [line.split(",") for line in lines[1:]]
    run.check(rows and all(len(r) == 12 and re.fullmatch(r"\d+\.\d", r[7]) for r in rows),
              "each visit in twelve columns, its nearest in tenths", repr(lines[1:3]))
    c172 = next((r for r in rows if r[2] == "a00003"), None)
    run.check(c172 is not None and c172[7] == "10.0" and c172[6].startswith("A FLYING CLUB"),
              "the C172 10.0 NM away, with its operator", repr(c172))
    for _ in range(2):
        screen.call("/api/log")
    status, visits = screen.json("/api/log?format=json")
    run.check(status == 200 and any(v["hex"] == "a00003" for v in visits["visits"]), "and as JSON")

    status, kind, raw = screen.call("/metrics")
    samples = [line for line in raw.decode("utf-8", "replace").splitlines() if line and not line.startswith("#")]
    bad = [line for line in samples if not re.fullmatch(r"skyscope_[a-z_]+ (-?\d+(\.\d+)?|NaN|[+-]Inf)", line)]
    run.check(status == 200 and samples and not bad, f"the metrics: {len(samples)} numbers", repr(bad[:3]))

    after = screen.json("/api/status")[1]["uptime_s"]
    run.check(after >= up, f"and the screen goes on (up {after} s)", f"restarted: up {up} s, now {after} s")


def test_mock(screen: Screen, run: Run, original: dict, server, install: str = None):
    import mock_feed

    print("A mock receiver")
    feed = server.feed
    url = original["receiver_url"]  # the mock's (test_settings)
    glass = Glass(screen)
    try:
        if glass.ui().get("asleep"):  # a Skyscope that is off asks for nothing
            ui = glass.ui()
            glass.tap(ui["width"] // 2, ui["height"] // 2)
            time.sleep(1.5)
        base = {**TEST_PLACE, "place": "TEST", "range_nm": 15, "map": "radar", "feed": "receiver", "receiver_url": url,
                "fallback": False, "refresh_s": 5, "most": 40, "alt_min": 0, "alt_max": 60000, "ground": False,
                "watch": [{"id": "N12345", "color": "red"}], "track_s": 0, "sleep_min": 0, "bedtime": False,
                "metric": False, "label": "callsign", "marker": "type",
                "glide": False, "sweep": False}  # each aircraft where its report put it, for the geometry below
        status, answer = screen.json("/api/settings", base)
        if not run.check(status == 200, "the Skyscope takes the receiver's address", str(answer)):
            return
        started = time.time()
        first = wait_for(lambda: feed.log(started), 30, 1)
        if not run.check(first is not None, "and asks it", f"no request to {url} (can the Skyscope reach this machine?)"):
            return
        run.check(first[0][2].startswith("esp-skyscope/"), f"saying who it is ({first[0][2]})")

        def kept():
            return {p["hex"] for p in screen.json("/api/aircraft")[1]["aircraft"]}

        def placed():
            return {p["id"]: p for p in glass.ui()["planes"]}

        showable = {h for h, _, _, f in mock_feed.FIXED if f.get("alt_baro") != "ground"}  # not those on the ground
        got = wait_for(lambda: kept() if kept() == showable else None, 20, 1)
        run.check(got is not None, "the aircraft kept are the ones that can be shown", f"{sorted(kept())}")

        # Each where it should be: the scope's middle is the place; north up; distances in proportion.
        ui = glass.ui()
        cx, cy = ui["width"] / 2, ui["height"] / 2
        p = wait_for(lambda: (lambda q: q if {"a00001", "a00002", "a00003", "a00004"} <= q.keys() else None)(placed()), 10)
        px_per_nm = ui["height"] / 2 / 15
        if run.check(p is not None, "the aircraft are on the glass"):
            n5, e10, s10, w5 = p["a00001"], p["a00002"], p["a00003"], p["a00004"]
            px_per_nm = (s10["y"] - cy) / 10
            run.check(abs(n5["x"] - cx) <= 2 and n5["y"] < cy, f"5 NM north is straight up ({n5['x']:.0f}, {n5['y']:.0f})")
            run.check(abs(s10["x"] - cx) <= 2 and s10["y"] > cy, "10 NM south straight down")
            run.check(abs(e10["y"] - cy) <= 2 and e10["x"] > cx, "10 NM east to the right")
            run.check(abs(w5["y"] - cy) <= 2 and w5["x"] < cx, "5 NM west to the left")
            ratio = (s10["y"] - cy) / max(1, cy - n5["y"])
            run.check(abs(ratio - 2) < 0.06, f"10 NM is twice as far as 5 ({ratio:.3f})")
            run.check(abs((e10["x"] - cx) - (s10["y"] - cy)) <= 2, "the same distance east as south")

        # Each drawn as its kind: by its type, its class or its description; and every one an airliner as a plain aircraft.
        kinds = wait_for(lambda: (lambda q: q if len(q) >= len(showable) else None)(
            {i: p["kind"] for i, p in placed().items() if i in mock_feed.KINDS}), 10, 1) or {}
        wrong = {i: (k, mock_feed.KINDS[i]) for i, k in kinds.items() if k != mock_feed.KINDS[i]}
        run.check(len(kinds) >= len(showable) and not wrong, f"each drawn as its kind ({len(set(kinds.values()))} kinds)",
                  f"{len(kinds)} placed, wrong: {wrong}")
        screen.json("/api/settings", {"marker": "plane"})
        plain = wait_for(lambda: (lambda q: q if q and all(p["kind"] == "airliner" for p in q.values()) else None)(placed()),
                         10, 1)
        run.check(plain is not None, "as a plain aircraft marker, every one an airliner")
        screen.json("/api/settings", {"ground": True, "marker": "type"})
        veh = wait_for(lambda: placed().get("a00029"), 20, 1)
        run.check(veh is not None and veh["kind"] == "vehicle", "a service vehicle on the ground, as a vehicle")
        screen.json("/api/settings", {"ground": False})

        # The filters, the most shown, and a watched aircraft.
        screen.json("/api/settings", {"ground": True})
        run.check(wait_for(lambda: "a00005" in placed(), 20, 1) is not None, "ground traffic when asked for")
        screen.json("/api/settings", {"ground": False, "alt_max": 20000})
        gone = wait_for(lambda: (lambda q: q if not {"a00002", "a00006", "a00007"} & q.keys() else None)(placed()), 20, 1)
        run.check(gone is not None, "an altitude limit hides those above it, and those without an altitude")
        screen.json("/api/settings", {"alt_max": 60000, "most": 1})
        few = wait_for(lambda: (lambda q: q if len(q) == 2 else None)(placed()), 20, 1)
        run.check(few is not None and "a00008" in few, "the most shown is the nearest one, and the watched aircraft too",
                  f"{sorted(placed())}")
        screen.json("/api/settings", {"most": 40})
        wait_for(lambda: "a00004" in placed(), 20, 1)
        screen.json("/api/settings", {"alt_min": 9000})
        low = wait_for(lambda: (lambda q: q if not {"a00003", "a00007"} & q.keys() and "a00001" in q else None)(placed()),
                       20, 1)
        run.check(low is not None, "a floor hides those below it, and those without an altitude", f"{sorted(placed())}")
        screen.json("/api/settings", {"alt_min": 0})

        # A shorter range: the far aircraft off the glass, the near ones further out, in proportion. The range is to the
        # nearer edge, so on a long glass 10 NM may still be on it the long way (11.2 NM at 7 on one of 800 x 1280).
        shorter = min(ui["width"], ui["height"])
        beyond = {h for h, side in (("a00002", ui["width"]), ("a00003", ui["height"])) if 7 * side / shorter < 9.5}
        far = wait_for(lambda: placed().get("a00004"), 20, 1)
        screen.json("/api/settings", {"range_nm": 7})
        near = wait_for(lambda: (lambda q: q if "a00004" in q and not beyond & q.keys() else None)(placed()), 20, 1)
        if run.check(near is not None and far is not None, "at 7 NM those 10 NM away are off the glass",
                     f"{sorted(placed())}"):
            ratio = (cx - near["a00004"]["x"]) / max(1, cx - far["x"])
            run.check(abs(ratio - 15 / 7) < 0.1, f"and 5 NM is 15/7 as far out ({ratio:.3f})")
        screen.json("/api/settings", {"range_nm": 15})
        wait_for(lambda: {"a00002", "a00003"} <= placed().keys(), 20, 1)

        # An aircraft card, in both units.
        p = placed().get("a00004")
        if p:
            glass.tap(p["x"], p["y"])
            card = glass.ui().get("card")
            run.check(bool(card) and "EMERG1" in card["title"], "a tap on the emergency opens its card",
                      json.dumps(card))
            if card:
                run.check(any("7700" in r for r in card["rows"]), "with its squawk")
                # Its photo, as Planespotters.net asks it shown: credited, with a QR code to its page.
                shown = wait_for(lambda: (glass.ui().get("card") or {}).get("photo"), 15, 1)
                run.check(shown == "Photo: A. Mock, planespotters.net", "and its photo, credited", str(shown))
                qr = (glass.ui().get("card") or {}).get("qr") or {}
                run.check(qr.get("reachable") and qr.get("size", 0) > 0, "with a QR code to its page", json.dumps(qr))
                feet = card["rows"][1]
                screen.json("/api/settings", {"metric": True})
                time.sleep(1.5)
                meters = (glass.ui().get("card") or {"rows": ["", ""]})["rows"][1]
                run.check(meters != feet, f"and in metric ({feet} / {meters})")
                screen.json("/api/settings", {"metric": False})
                glass.tap(p["x"], p["y"])

        # No aircraft at all: the glass emptied, a card whose aircraft is gone closed, and no error said.
        p = placed().get("a00001")
        if p:
            glass.tap(p["x"], p["y"])
        feed.set(scenario="empty")
        emptied = wait_for(lambda: not placed() and not kept(), 20, 1)
        run.check(emptied is not None, "an empty sky empties the glass", f"{sorted(placed())}")
        ui = glass.ui()
        run.check(not ui.get("card"), "and the card of an aircraft that is gone closes")
        mine = next((f for f in screen.json("/api/status")[1]["feeds"] if f["feed"] == "receiver"), {})
        run.check(not mine.get("error") and not mine.get("waiting") and "again in" not in ui["status"],
                  f"and it is no error ({ui['status']})", json.dumps(mine))
        feed.set(scenario="fixed")
        run.check(wait_for(lambda: kept() == showable, 20, 1) is not None, "the aircraft come back")
        if p and ui.get("picked"):
            glass.tap(*glass.clear_spot(glass.ui()) or (10, 10))

        # An aircraft flying: further east on the glass at each report, at about its speed.
        feed.set(scenario="moving")
        a = wait_for(lambda: placed().get("c00001"), 20, 1)
        t0 = time.time()
        time.sleep(20)
        b = placed().get("c00001")
        if run.check(a is not None and b is not None, "a moving aircraft is on the glass"):
            nm = (b["x"] - a["x"]) / px_per_nm
            expected = 480 / 3600 * (time.time() - t0)
            run.check(b["x"] > a["x"] and abs(b["y"] - a["y"]) <= 2, f"flying east ({a['x']:.0f} to {b['x']:.0f})")
            run.check(abs(nm - expected) < 0.35 * expected, f"at about 480 kt ({nm:.2f} NM in {time.time() - t0:.0f} s, "
                      f"{expected:.2f} expected)")

        # What a receiver should not send: the aircraft that can be read kept, the rest left out, nothing broken.
        up = screen.json("/api/status")[1]["uptime_s"]
        feed.set(scenario="odd")
        readable = {k for _, k in mock_feed.ODD if k}
        got = wait_for(lambda: kept() if kept() == readable else None, 20, 1)
        run.check(got is not None, "odd entries: the readable aircraft kept, the rest left out",
                  f"{sorted(kept() ^ readable)} differ")
        for path in ("/api/aircraft", "/api/ui"):
            raw = screen.call(path)[2]
            try:
                raw.decode("utf-8")
                good = True
            except UnicodeDecodeError as e:
                good, why = False, str(e)
            run.check(good, f"odd entries: {path} is good UTF-8, words cut between characters", "" if good else why)
        q = placed().get("a0000d")
        if q:
            glass.tap(q["x"], q["y"])
            card = glass.ui().get("card")
            run.check(bool(card) and card["title"].startswith("ÄÖÜ✈"), f"odd entries: a name in UTF-8 on a card "
                      f"({card and card['title']})")
            glass.tap(q["x"], q["y"])
        s = screen.json("/api/status")[1]
        run.check(s["uptime_s"] >= up and s["loops_per_s"] > 3, "odd entries: and the screen goes on")
        feed.set(scenario="fixed")

        # A crowd: 4500 aircraft in 600 KB, near the most a reply may be, read without running out of memory.
        feed.set(scenario="crowd")
        since = time.time()
        wait_for(lambda: [r for r in feed.log(since) if r[3] == "ok"], 20, 0.5)
        time.sleep(8)
        s = screen.json("/api/status")[1]
        mine = next((f for f in s["feeds"] if f["feed"] == "receiver"), {})
        run.check(not mine.get("error") and s["feed_bytes"] > 500_000 and s["records"]["flights"] >= 40,
                  f"4500 aircraft: read ({s['feed_bytes'] // 1024} KB, {s['records']['flights']} kept)", json.dumps(mine))
        run.check(s["feed_parse_ms"] < 10000, f"in {s['feed_parse_ms']} ms")  # some 6 s (read whole: over a minute)
        run.check(s["heap_free"] >= HEAP_LEAST and s["uptime_s"] >= up, f"internal RAM free {s['heap_free'] // 1024} KB, "
                  f"largest {s['heap_largest'] // 1024} KB")
        run.check(s["frame_ms_max"] < 1000, f"longest frame {s['frame_ms_max']} ms")
        feed.set(scenario="fixed")

        # A busy sky: 600 aircraft, of which the Skyscope keeps what it can show.
        feed.set(scenario="busy")
        busy = wait_for(lambda: (lambda s: s if s["records"]["flights"] >= 40 else None)(screen.json("/api/status")[1]), 20, 1)
        time.sleep(6)
        s = screen.json("/api/status")[1]
        run.check(busy is not None and s["records"]["flights"] <= 60, f"600 aircraft: {s['records']['flights']} kept")
        run.check(s["feed_parse_ms"] < 2500, f"read in {s['feed_parse_ms']} ms")  # some 1.2 s (read whole: 5 s)
        run.check(s["heap_free"] >= HEAP_LEAST, f"internal RAM free {s['heap_free'] // 1024} KB")
        run.check(s["frames_per_s"] > 0, f"{s['frames_per_s']} frames a second, longest {s['frame_ms_max']} ms")
        feed.set(scenario="fixed")

        # Failures: each waited out as long as it should be, and recovered from.
        def fault(name, what, wait_least, wait_most, words="", times=1, settle=2):
            """`name` for `times` requests in a row (the Skyscope tries a broken one again at once, on a new connection):
            left alone between `wait_least` and `wait_most` seconds after the last, and recovered from."""
            feed.set(fault=name, times=times)
            since = time.time()
            hit = wait_for(lambda: (lambda h: h if len(h) >= times else None)(
                [r for r in feed.log(since) if r[3] == what]), 60 + 15 * times, 0.5)
            if not run.check(bool(hit), f"{name}: answered" + (f" {times} times" if times > 1 else "")):
                return
            at = hit[-1][0]
            time.sleep(max(0.0, at + settle - time.time()))
            # A slow screen may still be taking a long answer in: its report, once it has.
            def receiver_waiting():
                st = screen.json("/api/status")[1]
                mine = next((f for f in st["feeds"] if f["feed"] == "receiver"), {})
                return (st, mine) if mine.get("waiting") else None
            st, mine = (wait_for(receiver_waiting, 10, 0.5) if wait_most >= 10 else None) or \
                (screen.json("/api/status")[1], {})
            if not mine:
                mine = next((f for f in st["feeds"] if f["feed"] == "receiver"), {})
            run.check(mine.get("waiting", False) or wait_most < 10, f"{name}: the receiver is left alone "
                      f"({mine.get('error', '')}, {mine.get('retry_in_s', '-')} s)")
            if words:
                run.check(words in glass.ui()["status"], f"{name}: the status line says so")
            # The receiver's own requests: an aircraft's photo or route asked of the mock meanwhile is none of them.
            nxt = wait_for(lambda: [r for r in feed.log(at + 0.1) if "aircraft" in r[1]], wait_most + 15, 0.5)
            gap = (nxt[0][0] - at) if nxt else None
            # Not asked: what the Skyscope says of its receiver then, to know why.
            now = screen.json("/api/status")[1]
            said = json.dumps({"receiver": next((f for f in now["feeds"] if f["feed"] == "receiver"), {}),
                               "source": now["feed_source"], "age_s": now["feed_age_s"], "up_s": now["uptime_s"],
                               "asleep": now["asleep"]})
            run.check(gap is not None and wait_least <= gap <= wait_most + 3,
                      f"{name}: asked again {gap:.0f} s later (between {wait_least} and {wait_most})" if gap else
                      f"{name}: asked again", said)
            ok = wait_for(lambda: [r for r in feed.log(at + 0.1) if r[3] == "ok"], 40, 0.5)
            run.check(bool(ok) and st["uptime_s"] <= screen.json("/api/status")[1]["uptime_s"],
                      f"{name}: recovered, without restarting")

        def tried_again(name, what):
            """`name` once: the Skyscope tries again at once, on a new connection, and nothing is said."""
            feed.set(fault=name, times=1)
            since = time.time()
            def after():
                log = feed.log(since)
                at = next((i for i, r in enumerate(log) if r[3] == what), None)
                ok = at is not None and next((r for r in log[at + 1:] if r[3] == "ok"), None)
                return (log[at], ok) if ok else None

            got = wait_for(after, 60, 0.2)
            hit = got and [got[0]]
            gap = got[1][0] - got[0][0] if got else 99
            limit = 14 if name == "slow" else 2  # after its 12 s timeout
            run.check(bool(hit) and gap <= limit, f"{name} once: tried again at once on a new connection ({gap:.1f} s)")
            mine = next((f for f in screen.json("/api/status")[1]["feeds"] if f["feed"] == "receiver"), {})
            run.check(not mine.get("waiting"), f"{name} once: and nothing is held against the receiver", json.dumps(mine))
            time.sleep(6)

        fault("429", "429", 28, 31, "again in")
        fault("429-reset", "429-reset", 28, 31)
        fault("500", "500", 13, 16)
        tried_again("truncated", "truncated")
        fault("truncated", "truncated", 13, 16, times=2)
        fault("bad-json", "bad-json", 13, 16)
        fault("no-list", "no-list", 13, 16)
        tried_again("close", "close")
        fault("close", "close", 13, 16, times=2)
        # A megabyte coming in before it is refused: the wait counted from then, which a slow Skyscope reaches later.
        fault("huge", "huge", 13, 25, settle=6)
        tried_again("slow", "slow")
        fault("slow", "slow", 25, 32, times=2, settle=14)  # each given up after the client's 12 s, then 15 s
        fault("404", "404", 13, 16)
        fault("html", "html", 13, 16)
        fault("blank", "blank", 13, 16)
        fault("403", "403", 118, 123, "again in")

        # Good answers sent another way: taken as any other, and the next asked at the refresh.
        for name in ("chunked", "redirect"):
            feed.set(scenario="empty")
            wait_for(lambda: not kept(), 20, 1)
            feed.set(scenario="fixed", fault=name, times=1)
            since = time.time()
            hit = wait_for(lambda: [r for r in feed.log(since) if r[3] == name], 20, 0.5)
            got = wait_for(lambda: kept() if kept() == showable else None, 15, 0.5)
            mine = next((f for f in screen.json("/api/status")[1]["feeds"] if f["feed"] == "receiver"), {})
            run.check(bool(hit) and got is not None and not mine.get("error"), f"{name}: the aircraft taken",
                      json.dumps(mine))
            if hit:
                nxt = wait_for(lambda: [r for r in feed.log(hit[0][0] + 0.1) if r[1] == "/data/aircraft.json"], 15, 0.5)
                gap = nxt[0][0] - hit[0][0] if nxt else 99
                run.check(gap <= 8, f"{name}: and the next asked at the refresh ({gap:.0f} s)")
        # A pace announced with a good answer: asked no more often than it says.
        feed.set(fault="paced", times=1)
        since = time.time()
        hit = wait_for(lambda: [r for r in feed.log(since) if r[3] == "paced"], 30, 0.5)
        if hit:
            nxt = wait_for(lambda: feed.log(hit[0][0] + 0.1), 40, 0.5)
            gap = nxt[0][0] - hit[0][0] if nxt else 0
            run.check(19 <= gap <= 24, f"paced: asked again {gap:.0f} s later (at most once in 20 s)")

        def status():
            return screen.json("/api/status")[1]

        def receiver():
            return next((f for f in status()["feeds"] if f["feed"] == "receiver"), {})

        # A receiver that cannot be found: said, and waited out; the address corrected, asked at once.
        screen.json("/api/settings", {"receiver_url": "http://nowhere.invalid/data/aircraft.json"})
        lost = wait_for(lambda: (lambda m: m if m.get("waiting") else None)(receiver()), 40, 1)
        run.check(lost is not None, f"an address that cannot be found: said ({lost and lost.get('error')})")
        run.check("again in" in glass.ui()["status"], "and the status line says when it is asked again")
        since = time.time()
        screen.json("/api/settings", {"receiver_url": url})
        back = wait_for(lambda: [r for r in feed.log(since) if r[3] == "ok"], 15, 0.5)
        run.check(bool(back) and back[0][0] - since < 6, "the address corrected: asked at once, not after the wait",
                  f"{back[0][0] - since:.0f} s" if back else "not asked")

        # Down for good with falling back allowed: an exchange stands in, and the receiver is had back once it answers.
        feed.set(fault="500", times=0)
        screen.json("/api/settings", {"fallback": True})
        stood = wait_for(lambda: (lambda x: x if x["feed_source"] != "receiver" and 0 <= x["feed_age_s"] < 10 else None)
                         (status()), 60, 1)
        run.check(stood is not None, f"the receiver down, falling back: {stood and stood['feed_source']} stands in")
        feed.set(fault="")
        had = wait_for(lambda: status()["feed_source"] == "receiver" and kept() == showable, 90, 1)
        run.check(had is not None, "and the receiver is had back when it answers again", status()["feed_source"])

        # The receiver chosen with no address and nothing else allowed: nothing asked, and the status line says why.
        screen.json("/api/settings", {"receiver_url": "", "fallback": False})
        since = time.time()
        said = wait_for(lambda: "No receiver address" in glass.ui()["status"], 15, 1)
        run.check(said is not None, "no receiver address: the status line says so", glass.ui()["status"])
        time.sleep(8)
        run.check(not [r for r in feed.log(since) if "aircraft" in r[1]], "and nothing is asked")
        screen.json("/api/settings", {"receiver_url": url})

        # The feed the Skyscope had, while its firmware is tried; kept awake (a Skyscope that is off asks for nothing).
        screen.json("/api/settings", {**original, "sleep_min": 0, "bedtime": False})
        test_mock_firmware(screen, run, server, url.rsplit("/data/", 1)[0] + "/firmware/manifest.json", install)
    finally:
        feed.set(scenario="fixed", fault="")
        put_back(screen, original)


INSTALL_FAILED = "The install failed; the Skyscope keeps the firmware it has."
SERVER_FAILED = "The update server could not be read."


def test_mock_firmware(screen: Screen, run: Run, server, source: str, install: str = None):
    print("A mock update server")
    feed, fw = server.feed, server.firmware
    status, f = screen.json("/api/firmware")
    if not f.get("updates"):
        print("  (built without updates)")
        return
    running = f["version"]
    published = own_manifest(f)

    def asked(what_from: str, since: float, seconds=30):
        return wait_for(lambda: [r for r in feed.log(since) if r[3].startswith(what_from)], seconds, 0.5)

    def firmware():
        return screen.json("/api/firmware")[1]

    def check(fault=""):
        """A check of the mock, `fault` its manifest's: the firmware the Skyscope says it has after it."""
        fw.set(fault=fault, times=1 if fault else 0)
        since = time.time()
        screen.json("/api/firmware", {"check": True})
        if not asked("manifest", since):
            return None
        time.sleep(1.5)  # the answer handed to the loop and on to the page
        return firmware()

    try:
        fw.set(version=running)
        since = time.time()
        status, _ = screen.json("/api/firmware", {"source": source})
        if not run.check(status == 200 and asked("manifest", since) is not None, "the Skyscope asks another update server",
                         f"{status}, nothing asked of {source}"):
            return
        run.check(screen.json("/api/firmware", {"source": "ftp://nowhere"})[0] == 400, "an address that is not http is refused")
        time.sleep(1.5)
        f = firmware()
        run.check(f["known"] and f["latest"] == running and not f["available"] and not f.get("error"),
                  f"the release running ({running}) is not offered", json.dumps(f))

        fw.set(version="9.9.9")
        f = check()
        run.check(f is not None and f["available"] and f["latest"] == "9.9.9", "a release that differs is offered",
                  json.dumps(f))
        if f:
            run.check(f.get("summary") == "A test release, 9.9.9" and f.get("release_url", "").endswith("/9.9.9"),
                      "with its summary and where it is published")

        # An update server that fails: said, and over at the next check that works.
        for fault in ("500", "bad-json", "no-build", "no-ota"):
            f = check(fault)
            run.check(f is not None and f.get("error") == SERVER_FAILED, f"{fault}: the update server's failure is said",
                      json.dumps(f))
            f = check()
            run.check(f is not None and not f.get("error") and f["available"], f"{fault}: and over at the next check",
                      json.dumps(f))

        # Installs that fail: nothing is written over the firmware running, the Skyscope goes on, and says so, and leaves
        # no connection open (a socket short, every new connection is turned away).
        sockets = screen.json("/api/status")[1].get("sockets")
        for fault, what in (("bin-404", "no image"), ("bin-close", "no answer"), ("bin-truncated", "cut short"),
                            ("bin-md5", "a wrong digest"), ("", "not an image")):
            fw.set(fault=fault, times=1 if fault else 0)
            if fault == "bin-md5":
                check()  # the manifest with the wrong digest; the image takes the fault
                fw.set(fault=fault, times=1)
            up = screen.json("/api/status")[1]["uptime_s"]
            since = time.time()
            screen.json("/api/firmware", {"install": True})
            got = asked("bin-", since)
            failed = wait_for(lambda: (lambda x: x if x.get("error") == INSTALL_FAILED and not x["installing"] else None)
                              (firmware()), 90, 1)
            s = screen.json("/api/status")[1]
            run.check(got is not None and failed is not None, f"{what}: the install fails and says so",
                      json.dumps(firmware()))
            run.check(s["uptime_s"] >= up and firmware()["version"] == running, f"{what}: the firmware running is kept")
            fed = wait_for(lambda: (lambda x: x if 0 <= x["feed_age_s"] < 15 else None)(screen.json("/api/status")[1]), 60)
            run.check(s["loops_per_s"] > 3 and fed is not None, f"{what}: and the screen goes on, its feed asked again")
            if sockets is not None:
                time.sleep(3)
                now = screen.json("/api/status")[1]["sockets"]
                # ESPHome's download leaves its connection open when the image is not there or no answer comes
                # (ota_http_request.cpp returns before container->end()): one socket each, until a restart. Fixed on
                # ESPHome's dev branch (esphome/esphome#21762), not yet in a release; once it is, allow none.
                known = 1 if fault in ("bin-404", "bin-close") else 0
                run.check(now <= sockets + known, f"{what}: no socket left open ({sockets} to {now})" +
                          (" (one is ESPHome's, known)" if known and now > sockets else ""))
                sockets = now
        f = check()
        run.check(f is not None and f["available"], "a failed install leaves the release on offer", json.dumps(f))

        if install:
            test_install(screen, run, server, install)
    finally:
        # The built-in update server is the mock's releases too, for a Skyscope sent to the mock: the one running.
        fw.set(fault="", version=running)
        if screen.up() and screen.json("/api/firmware", {"source": published})[0] == 200:
            f = wait_for(lambda: (lambda x: x if x.get("known") and x.get("latest") == running else None)(firmware()),
                         30, 1)
            run.check(f is not None and not f.get("error"), "the built-in update server put back", json.dumps(firmware()))


def test_install(screen: Screen, run: Run, server, image: str):
    from pathlib import Path

    print(f"Installing {Path(image).name} from the mock")
    feed, fw = server.feed, server.firmware
    data = Path(image).read_bytes()
    if not run.check(data[:1] == b"\xe9" and len(data) > 500_000, "the image is a firmware", f"{len(data)} bytes"):
        return
    original = screen.json("/api/settings")[1]
    fw.set(version="9.9.9-test", fault="", image=image)
    try:
        since = time.time()
        screen.json("/api/firmware", {"check": True})
        f = wait_for(lambda: (lambda x: x if x.get("latest") == "9.9.9-test" and x["available"] else None)
                     (screen.json("/api/firmware")[1]), 30, 1)
        if not run.check(f is not None, "offered"):
            return
        started = time.time()
        screen.json("/api/firmware", {"install": True})
        installing = wait_for(lambda: screen.json("/api/firmware")[1]["installing"], 15, 0.5)
        run.check(installing is not None, "installing")
        served = wait_for(lambda: [r for r in feed.log(since) if r[3] == "bin-ok"], 180, 1)
        run.check(served is not None, f"downloaded whole ({len(data) // 1024} KB)")
        run.check(wait_for(lambda: not screen.up(), 60, 1) is not None, "the Skyscope restarts")
        run.check(wait_for(screen.up, 120) is not None, f"and comes back ({time.time() - started:.0f} s)")
        s = screen.json("/api/status")[1]
        run.check(s["uptime_s"] < 180, f"up {s['uptime_s']} s")
        run.check(not differing(screen, original), "every setting kept", differing(screen, original))
    finally:
        fw.set(image="", version="9.9.9")


def test_maps(screen: Screen, run: Run, original: dict, server=None):
    """Each map drawn whole: from the mock (`server`), each asked of its own map's server, or from the world."""
    print("Maps (each drawn whole, without a tile error)")
    if server:
        import mock_services
    for name in MAPS:
        since = time.time()
        status, _ = screen.json("/api/settings", {"map": name})
        if not run.check(status == 200, f"{name}: taken"):
            continue
        if name == "radar":
            time.sleep(3)
            continue
        started = time.monotonic()

        def drawn():
            s = screen.json("/api/status")[1]
            return s if s["tiles_total"] > 0 and s["tiles_done"] >= s["tiles_total"] else None

        time.sleep(2)  # the new plan reaches the worker
        s = wait_for(drawn, 90)
        last = screen.json("/api/status")[1]
        run.check(s is not None, f"{name}: every tile in {time.monotonic() - started:.0f} s",
                  f"{last['tiles_done']}/{last['tiles_total']}, {last['tile_error']}")
        run.check(not last["tile_error"], f"{name}: no tile error", last["tile_error"])
        run.check(last["heap_free"] >= HEAP_LEAST, f"{name}: internal RAM free {last['heap_free'] // 1024} KB")
        if server:
            # A map seen before in the run is drawn from the Skyscope's cache, and asks nothing.
            asked = {r[1].split("/")[1] for r in server.feed.log(since) if r[3] == "tile"}
            run.check(asked <= {mock_services.TILE_SERVERS[name]},
                      f"{name}: its tiles asked of its own server" if asked else f"{name}: drawn from the cache",
                      ", ".join(sorted(asked)))
    screen.json("/api/settings", {"map": original["map"]})


def test_airspace(screen: Screen, run: Run, original: dict, server=None):
    """The FAA's airspace at the test place: the mock's (`server`), exactly what it sent, or the FAA's own."""
    print("Airspace (the mock's)" if server else "Airspace (the FAA's, at a test place)")
    base = {**TEST_PLACE, "place": "TEST", "map": "radar", "airspace": True}
    if server:
        import mock_services
        areas = len(mock_services.AREAS)
    # The radar first, and a window of the loop's report (5 s) after it: the gaps measured below are the airspace's,
    # not the change of map's.
    screen.json("/api/settings", {**base, "airspace": False, "range_nm": 30})
    time.sleep(11)
    for nm, runways in ((30, True), (250, False)):
        # The Skyscope's own airspace may be shown already (it keeps the last until the next comes): this place's is a
        # reply after this change.
        before = screen.json("/api/status")[1]["airspace_rev"]
        status, _ = screen.json("/api/settings", {**base, "range_nm": nm})
        if not run.check(status == 200, f"{nm} NM: taken"):
            continue
        # The worker asks once the new plan reaches it: the FAA's server takes a few seconds to answer.
        def read():
            s = screen.json("/api/status")[1]
            fresh = s["airspace_rev"] != before
            if server:
                expected = (areas, len(mock_services.RUNWAYS) if runways else 0)
                return s if fresh and (s["airspace_areas"], s["airspace_runways"]) == expected else None
            return s if fresh and s["airspace_areas"] > 0 and (s["airspace_runways"] > 0) == runways else None

        s = wait_for(read, 60)
        last = screen.json("/api/status")[1]
        if not run.check(s is not None, f"{nm} NM: {last['airspace_areas']} areas, {last['airspace_runways']} runways "
                         f"in {last['airspace_bytes'] // 1024} KB", last["airspace_error"] or "nothing came"):
            continue
        run.check(not last["airspace_error"], f"{nm} NM: no error", last["airspace_error"])
        time.sleep(6)  # drawn, and a few seconds of the loop after it
        last = screen.json("/api/status")[1]
        run.check(last["heap_free"] >= HEAP_LEAST, f"{nm} NM: internal RAM free {last['heap_free'] // 1024} KB")
        run.check(last["loop_gap_max_ms"] < 1000, f"{nm} NM: the loop's longest gap {last['loop_gap_max_ms']} ms")
        run.check(last["airspace_draw_ms"] < 500, f"{nm} NM: drawn in {last['airspace_draw_ms']} ms")
    # The radar without its scope: the airspace and the aircraft alone, in each phosphor.
    for tint in ("green", "amber", "blue", "white", "red", "violet", "#ff66cc"):
        status, answer = screen.json("/api/settings", {"scope": False, "tint": tint})
        run.check(status == 200 and answer["scope"] is False and answer["tint"] == tint, f"no scope, {tint}: taken")
    time.sleep(11)  # the steps a second are counted over five, reported as each five ends
    s = screen.json("/api/status")[1]
    run.check(s["sweep_steps_per_s"] == 0, "and no beam turns without it", f"{s['sweep_steps_per_s']} steps a second")
    status, answer = screen.json("/api/settings", {"scope": True})
    run.check(status == 200 and answer["scope"] is True, "the scope back")
    status, answer = screen.json("/api/settings", {"airspace": False})
    run.check(status == 200 and answer["airspace"] is False, "switched off")
    time.sleep(3)
    s = screen.json("/api/status")[1]
    run.check(s["loop_gap_max_ms"] < 1000 and s["heap_free"] >= HEAP_LEAST, "and the screen goes on without it")
    screen.json("/api/settings", {k: original[k] for k in ("lat", "lon", "place", "range_nm", "map", "airspace", "scope",
                                                          "tint")})


def test_reboot(screen: Screen, run: Run, original: dict, origin: str = ""):
    print("Restart")
    screen.json("/api/reboot", {})
    run.check(wait_for(lambda: not screen.up(), 30, 1) is not None, "it goes down")
    run.check(wait_for(screen.up, 90) is not None, "and comes back")
    s = screen.json("/api/status")[1]
    run.check(s["uptime_s"] < 120, f"up {s['uptime_s']} s")
    run.check(not differing(screen, original), "every setting kept", differing(screen, original))
    if origin:
        run.check(s.get("divert") == origin, "and still sent to the mock")


# The views the soak goes around with CHURN: every map (the mock's tiles in place of each), near and far, dark and light.
CHURN = [{"map": "streets", "range_nm": 15, "theme": "light"}, {"map": "satellite", "range_nm": 40},
         {"map": "radar", "range_nm": 25}, {"map": "sectional", "range_nm": 7, "theme": "dark"},
         {"map": "osm", "range_nm": 100}, {"map": "topo", "range_nm": 5, "theme": "light"},
         {"map": "ifr_low", "range_nm": 30}, {"map": "ifr_high", "range_nm": 150, "theme": "dark"}]
# The records that grow as the Skyscope runs, and how far each may: past this a record is not being let go of. The aircraft
# symbols are held to a megabyte (view.cpp), however many that is.
RECORD_MOST = {"symbol_kb": 1024, "label_images": 200, "spot_of": 400, "box_of": 400, "drawn": 400, "again": 400,
               "tracks": 600, "cached_tiles": 400}


def test_soak(screen: Screen, run: Run, minutes: float, churn: float, server, asleep: float = 0):
    """Memory over time against the mock: its 80 circling aircraft (every kind through every heading), two of them
    watched, the most the glass shows."""
    print(f"Memory over {minutes:g} minutes" + (f", the view changed every {churn:g}" if churn else "") +
          (f", the screen off every other {asleep:g}" if asleep else ""))
    server.feed.set(scenario="circling")
    try:
        status, answer = screen.json("/api/settings", {"most": 60, "glide": True, "track_s": 60, "watch": [
            {"id": "N30001", "color": "red"}, {"id": "N30005", "color": "blue"}]})
        if run.check(status == 200, "the circling aircraft, two watched", str(answer)):
            soak(screen, run, minutes, churn, asleep)
    finally:
        server.feed.set(scenario="fixed")
        if asleep:
            screen_off(screen, False)


def soak(screen: Screen, run: Run, minutes: float, churn: float, asleep: float = 0):
    """With `asleep`, the screen off for that many minutes after each as many on: it still asks for the aircraft then
    (asleep.h), and its memory is watched the same. The view is not changed while it is off (nothing is drawn)."""
    samples, rounds = [], []  # every sample; and with churn, the one at each return to CHURN's first view
    end = time.monotonic() + minutes * 60
    next_change, step = time.monotonic(), 0
    worst, up, last = {}, 0, time.time()
    off, next_turn, stale = False, time.monotonic() + asleep * 60, 0
    while time.monotonic() < end:
        if time.time() - last > 120:
            raise Slept(f"this machine was asleep for {(time.time() - last) / 60:.0f} minutes")
        last = time.time()
        if asleep and time.monotonic() >= next_turn:
            off = not off
            run.check(screen_off(screen, off), "the screen " + ("off" if off else "on again"))
            next_turn = time.monotonic() + asleep * 60
            if not off:
                next_change = time.monotonic()  # the view held while it was off: changed now
        if churn and not off and time.monotonic() >= next_change:
            screen.json("/api/settings", CHURN[step % len(CHURN)])
            next_change = time.monotonic() + churn * 60
            if step % len(CHURN) == 0 and step:
                time.sleep(20)  # its tiles drawn (from the cache, if it keeps them)
                s = screen.json("/api/status")[1]
                rounds.append((s["heap_free"], s["psram_free"]))
                print(f"    round {len(rounds)}: free {s['heap_free'] // 1024} KB, PSRAM {s['psram_free'] // 1024} KB")
            step += 1
        s = screen.json("/api/status")[1]
        if not run.check(s["uptime_s"] >= up, "no restart", f"restarted ({s.get('reset_reason')})"):
            return
        up = s["uptime_s"]
        if off and not 0 <= s.get("feed_age_s", -1) < 30:
            stale += 1  # the aircraft no longer coming with the screen off
        samples.append((s["heap_free"], s["heap_largest"]))
        for k, v in s["records"].items():
            worst[k] = max(worst.get(k, 0), v)
        print(f"    {len(samples):3d}:{' off' if off else ''} free {s['heap_free'] // 1024} KB, largest {s['heap_largest'] // 1024} KB, "
              f"{s.get('sockets', '-')} sockets, PSRAM {s['psram_free'] // 1024} KB, {s['aircraft']} aircraft, "
              f"{s['records']['symbols']} symbols in {s['records'].get('symbol_kb', '-')} KB, "
              f"{s['records']['cached_tiles']} tiles")
        print("           " + ", ".join(f"{k} {v}" for k, v in s["records"].items()
                                       if k not in ("symbols", "symbol_kb", "cached_tiles")))
        time.sleep(30)
    if asleep:
        run.check(stale == 0, "the aircraft kept coming with the screen off", f"{stale} samples without a fresh report")
    lows = [f for f, _ in samples]
    run.check(min(lows) >= HEAP_LEAST, f"never under {HEAP_LEAST // 1024} KB free", f"{min(lows) // 1024} KB")
    if len(samples) >= 6:
        third = len(lows) // 3
        first, last = sum(lows[:third]) / third, sum(lows[-third:]) / third
        run.check(last >= first - 20_000, "free memory not falling",
                  f"{first / 1024:.0f} KB in the first third, {last / 1024:.0f} KB in the last")
    for k, most in RECORD_MOST.items():
        if k in worst:
            run.check(worst[k] <= most, f"{k} at most {worst[k]}", f"over {most}")
        else:
            run.check(False, f"{k} reported", "not in /api/status (older firmware?)")
    if len(rounds) >= 2:
        # The first round is after the tile cache filled once; each later one at the same view should be no lower.
        (h0, p0), (h1, p1) = rounds[0], rounds[-1]
        run.check(h1 >= h0 - 16_000, f"internal RAM at the same view, round 1 and {len(rounds)}: "
                  f"{h0 // 1024} and {h1 // 1024} KB")
        run.check(p1 >= p0 - 512_000, f"PSRAM at the same view: {p0 // 1024} and {p1 // 1024} KB")
    elif churn:
        print("  (too short for the views to come around twice: no comparison of rounds)")


WAYS = ("own", "portrait", "landscape", "both")


def turns_for(native: str, way: str) -> list:
    """The ways up a run goes through, each (its name, its rotation), for `way` of WAYS on a panel whose own way up is
    `native` ("800x1280", /api/status's glass_native). The panel's own comes first; a square glass has no other."""
    w, h = (int(n) for n in native.split("x"))
    if w == h:
        return [("square", 0)]
    own, other = ("portrait", "landscape") if h > w else ("landscape", "portrait")
    return [(name, turn) for name, turn in ((own, 0), (other, 90)) if way in (name, "both") or (way == "own" and not turn)]


def turn_glass(screen: Screen, run: Run, settings: dict, name: str, only: bool):
    """The test's `settings` taken, with the glass at their rotation and drawn whole. The settings as the Skyscope keeps
    them; {} where this board turns no picture (a failure if it is the `only` way asked for); None where it failed."""
    turns = screen.json("/api/settings")[1].get("rotation") != settings["rotation"]
    status, answer = screen.json("/api/settings", settings)
    if not run.check(status == 200, "the test's settings taken", str(answer)):
        return None
    if turns:
        # Another way up restarts the Skyscope (still sent to the mock).
        wait_for(lambda: not screen.up(), 15, 1)
        if not run.check(wait_for(screen.up, 90) is not None, f"the glass at {settings['rotation']}, after a restart"):
            return None
    # The setting is kept on every board; what the status says is how the picture is turned.
    if screen.json("/api/status")[1].get("rotation") != settings["rotation"]:
        if only:
            run.check(False, f"the glass in {name}", "this board's firmware turns no picture")
        else:
            print(f"  (this board's firmware turns no picture: not tried in {name})")
        return {}
    ui = wait_for(lambda: (lambda u: u if u.get("screen_width") else None)(screen.json("/api/ui")[1]), 20, 1) or {}
    w, h = ui.get("screen_width", 0), ui.get("screen_height", 0)
    if not run.check(name == ("square" if w == h else "landscape" if w > h else "portrait"),
                     f"the glass in {name} ({w} x {h})"):
        return None
    # The map drawn whole, and a window of the Skyscope's report after it (5 s): its first frames after the restart
    # are not what the checks measure.
    wait_for(lambda: (lambda s: s["tiles_total"] > 0 and s["tiles_done"] >= s["tiles_total"])(
        screen.json("/api/status")[1]) or None, 60)
    time.sleep(11)
    return screen.json("/api/settings")[1]


def test_settings(origin: str) -> dict:
    """Every setting, as a new Skyscope has them but for the test place, the mock's receiver and a darker map: what
    every group against the mock starts from, so no Skyscope's own choices (its beam off, its aircraft filtered, its way
    up) make one run differ from another."""
    return {**TEST_PLACE, "located": True, "place": "TEST", "range_nm": 15, "map": "streets", "custom_url": "",
            "theme": "dark", "map_brightness": 100, "tile_scale": 0, "rings": True, "place_names": True,
            "airspace": False, "tint": "green", "scope": True, "sweep": True,
            "feed": "receiver", "receiver_url": origin + "/data/aircraft.json", "fallback": False, "refresh_s": 5,
            "alt_min": 0, "alt_max": 60000, "ground": False, "most": 30, "marker": "type", "label": "auto",
            "by_altitude": True, "glide": True, "track_s": 60, "watch": [], "rotation": 0, "metric": False,
            "brightness": 80, "sleep_min": 0, "bedtime": False, "bed_off": "22:00", "bed_on": "07:00",
            "bed_wake": True, "timezone": "UTC0", "weather_station": "", "radar_overlay": False,
            "radar_loop": False, "tour": False}


def divert(screen: Screen, origin: str) -> bool:
    """Every request the Skyscope makes sent to `origin` ("" for none), from the restart this makes."""
    if screen.json("/api/test", {"divert": origin})[0] != 200:
        return False
    wait_for(lambda: not screen.up(), 30, 1)
    if wait_for(screen.up, 90) is None:
        return False
    return screen.json("/api/status")[1].get("divert", "") == origin


def run_groups(screen: Screen, run: Run, test: dict, server, origin: str, args, first: bool):
    """The groups chosen, the glass one way up. An image to install (--install) goes on in the `first` way alone: it is
    the same firmware whichever way up."""
    if args.soak:
        # The soak alone: memory over time.
        test_soak(screen, run, args.soak, args.churn, server, args.asleep)
        return
    test_basics(screen, run, test)
    test_calendar(screen, run, test)
    test_airspace(screen, run, test, server)
    if not args.no_touch:
        test_touch(screen, run, test, server)
    if args.maps:
        test_maps(screen, run, test, server)
    if args.reboot:
        test_reboot(screen, run, test, origin)
    if args.mock:
        test_mock(screen, run, test, server, args.install if first else None)
    if args.sleep:
        test_sleep(screen, run, test)
        test_asleep(screen, run, test, server)


def against_mock(screen: Screen, run: Run, args):
    """Every group but the public one: the Skyscope sent to the mock, which stands in for every service it asks."""
    import mock_feed

    server = mock_feed.Server(port=args.port, **TEST_PLACE).start()
    origin = f"http://{own_address_toward(args.address)}:{server.port}"
    started = time.time()
    try:
        print("Sent to the mock (the Skyscope restarts)")
        if not run.check(divert(screen, origin), "every request goes to the mock",
                         f"can the Skyscope reach {origin}?"):
            return
        ways = turns_for(screen.json("/api/status")[1]["glass_native"], args.way)
        for n, (name, rotation) in enumerate(ways):
            if len(ways) > 1:
                print(f"==== {name.capitalize()} ({n + 1} of {len(ways)})")
                run.way = name
            server.feed.set(scenario="fixed", fault="")  # as at the start, whatever the way before left
            test = turn_glass(screen, run, {**test_settings(origin), "rotation": rotation}, name, len(ways) == 1)
            if test:
                run_groups(screen, run, test, server, origin, args, first=n == 0)
        run.way = ""
        # Nothing the Skyscope asked was beyond the mock (named by its server alone: a path may hold a place).
        unknown = sorted({r[1].split("/")[1] for r in server.feed.log(started) if r[3] == "unknown"})
        run.check(not unknown, "every request answered by the mock", ", ".join(unknown))
    finally:
        print("Back to the world (the Skyscope restarts)")
        run.check(divert(screen, ""), "requests go where they should again")
        server.stop()


def test_public(screen: Screen, run: Run):
    """The public services the Skyscope is made for, each asked at the test place: what the mock stands in for."""
    print("Public services (at a test place)")
    base = {**TEST_PLACE, "place": "TEST", "range_nm": 15, "map": "radar", "airspace": False, "fallback": False,
            "place_names": True, "radar_overlay": False, "radar_loop": False, "weather_station": "KJFK",
            "sleep_min": 0, "bedtime": False, "tour": False}
    status, answer = screen.json("/api/settings", base)
    if not run.check(status == 200, "the test place taken", str(answer)):
        return
    for name in ("adsb_fi", "adsb_lol"):
        since = time.monotonic()
        screen.json("/api/settings", {"feed": name})

        def answered():
            s = screen.json("/api/status")[1]
            mine = next((f for f in s["feeds"] if f["feed"] == name), {})
            fresh = s["feed_source"] == name and 0 <= s["feed_age_s"] < time.monotonic() - since
            return s if fresh and not mine.get("error") else None

        s = wait_for(answered, 60)
        run.check(s is not None, f"{name}: answers, {s and s['aircraft']} aircraft",
                  json.dumps(screen.json("/api/status")[1].get("feeds")))
    test_firmware(screen, run)
    base = screen.json("/api/settings")[1]
    test_airspace(screen, run, base)
    test_maps(screen, run, base)
    test_radar_overlay(screen, run)
    if screen.call("/api/ui")[0] == 404:
        print("  (no test API: the weather page is not looked at)")
        return
    test_weather(screen, run, Glass(screen), "KJFK")


def kept_settings(address: str):
    from pathlib import Path

    name = "".join(c if c.isalnum() or c in ".-" else "_" for c in address.removeprefix("http://"))
    return Path(__file__).resolve().parent / "build" / f"settings-{name}.json"


def put_back(screen: Screen, original: dict, tries: int = 8) -> bool:
    """`original` given back to the Skyscope until it has taken it, a few seconds between tries. A calendar's address is
    never sent by the Skyscope, so it is not in `original`: where there was none, a test's is taken away. Its own
    calendar may have a flight due by now, which it then follows: that is as it should be too."""
    begun = {"follow", "follow_hex", "own_range_nm", "range_nm", "calendar_follow", "calendar_last"}
    given = {**original, "calendar_url": ""} if original.get("calendar_set") is False else original
    for _ in range(tries):
        try:
            now = screen.json("/api/settings")[1]
            if now == original:
                return True
            if original.get("calendar_set") and now.get("follow") and now["follow"] == now.get("calendar_follow") and \
                    now.get("calendar_last", 0) > original.get("calendar_last", 0) and \
                    all(now.get(k) == v for k, v in original.items() if k not in begun):
                return True
            screen.json("/api/settings", given)
        except (OSError, ValueError):
            pass
        time.sleep(4)
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("address", help="the Skyscope's address (an IP or name.local)")
    parser.add_argument("--maps", action="store_true")
    parser.add_argument("--reboot", action="store_true")
    parser.add_argument("--no-touch", action="store_true")
    parser.add_argument("--sleep", action="store_true")
    parser.add_argument("--mock", action="store_true")
    parser.add_argument("--install", metavar="IMAGE", help="with --mock: install this firmware.ota.bin from the mock")
    parser.add_argument("--soak", type=float, metavar="MINUTES")
    parser.add_argument("--churn", type=float, metavar="MINUTES", default=0)
    parser.add_argument("--asleep", type=float, metavar="MINUTES", default=0,
                        help="with --soak: the screen off for this long after each as long on")
    parser.add_argument("--way", choices=WAYS, default="own", help="which way up the glass is: the panel's own unless given")
    parser.add_argument("--port", type=int, default=8095,
                        help="the mock's port: another for each Skyscope tested at once (each let through a firewall)")
    parser.add_argument("--public", action="store_true", help="the public services alone, at a test place")
    parser.add_argument("--restore", action="store_true", help="put back the settings a run could not")
    args = parser.parse_args()

    sys.stdout.reconfigure(line_buffering=True)  # a soak's samples as they come, through a pipe too
    screen = Screen(args.address)
    # A Skyscope a run before has just restarted, or one slow on its Wi-Fi, is given a moment.
    if wait_for(screen.up, 30, 1) is None:
        raise SystemExit(f"No Skyscope answers at {screen.base}")
    saved = kept_settings(args.address)
    if not args.public and screen.json("/api/status")[1].get("divert") is None:
        raise SystemExit("This firmware has no test API (test_api: false): only --public runs on it")
    if args.restore:
        if screen.json("/api/status")[1].get("divert"):
            print("Back to the world:", "done" if divert(screen, "") else "the Skyscope did not take it; restart it")
        if not saved.exists():
            raise SystemExit(f"No settings kept for {args.address} ({saved})")
        ok = put_back(screen, json.loads(saved.read_text()))
        if ok:
            saved.unlink()
        raise SystemExit("Settings put back" if ok else "The Skyscope did not take them; try again")
    if saved.exists():
        raise SystemExit(f"A run before could not put the settings back: tests/device_test.py {args.address} --restore "
                         f"({saved}), or remove that file")
    run = Run()
    status, original = screen.json("/api/settings")
    if status != 200:
        raise SystemExit("The Skyscope gave no settings")
    saved.parent.mkdir(parents=True, exist_ok=True)
    saved.write_text(json.dumps(original))
    # No finger on the glass upsets the run (a firmware without the test API has no lock: a --public run goes on).
    if screen.json("/api/status")[1].get("divert") is not None:
        print("Touches on the Skyscope:", "off while the tests run" if screen.lock_touch(True) else "could not be turned off")
    try:
        if args.public:
            test_public(screen, run)
        else:
            against_mock(screen, run, args)
    except Slept as e:
        print(f"STOPPED: {e}; what came after it means nothing. Run it again with this machine kept awake.")
        run.failed += 1
    finally:
        if screen.locked_at and not screen.lock_touch(False):
            print(f"Touches stay off for up to {TOUCH_LOCK_S // 60} minutes: the Skyscope did not take the unlock")
        changed = not screen.up() or screen.json("/api/settings")[1] != original
        if not changed or put_back(screen, original):
            saved.unlink()
            if changed:
                print("Settings put back")
        else:
            print(f"SETTINGS NOT PUT BACK: kept in {saved}; tests/device_test.py {args.address} --restore")
            run.failed += 1
    print(f"{run.failed} FAILED" if run.failed else "All passed")
    sys.exit(1 if run.failed else 0)


if __name__ == "__main__":
    main()
