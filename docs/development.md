# Development

How the code is laid out, how to build and test it, and how releases are made. Back to the [README](../README.md).

## Layout

- `skyscope.yaml`: the device config. `boards/`: one file per board, picked by the `board`
  substitution; `boards/common/`: what boards share, which their files include.
- `components/skyscope/`: the firmware, an ESPHome external component. `skyscope.h` explains how its two threads
  share the work. The headers that need no Skyscope are plain C++ with no ESPHome or ESP-IDF includes, so the host tests
  can build them; `AGENTS.md` lists them.
- `components/rgb_panel/`: the LCD 2.8B's display driver.
- `tests/`: the host tests, the page's tests, and the tests against a real Skyscope with the mock they use.
- `tools/`: the release manifest, the aircraft sheet, the emblem, the screenshots, and the wake category table.

## Building

- `make firmware` builds for `BOARD` (the AMOLED 2.41 unless told another), with the ESPHome version in the `Makefile`
  (`make firmware-esphome` installs it). `make firmware-all` builds every board, as a release does.
- `make firmware-flash DEVICE=<address or serial port>` builds and installs. The Skyscope shows **Updating** while a
  build sent over Wi-Fi comes in.
- `make` builds the firmware and runs `make test` (and `make test-esp32` too, given `DEVICE`).
- `make help` lists every target; `make clean` removes what the build and tests leave, keeping ESPHome's toolchain.
- `make factory-reset DEVICE=<address>` (with `PASSWORD=<its web password>` where one is set) erases everything a
  Skyscope keeps and restarts it as a new one, as its menu's **Factory reset** does. It asks first.

## Tests that need no Skyscope

`make test` runs these, as CI does on every push and before every release. It needs a C++20 compiler, Python 3 and
Node 18 or newer.

- `make test-host`: the C++ host tests (`tests/test_host.cpp`), with the address and undefined-behavior sanitizers.
  `tests/run.sh reply.json` reads a saved feed reply too.
- `make test-python`: the release manifest, the mock the device tests use, the mock radio, `tools/screenshots.py`, `tools/rehearsal.py`,
  and that the web server prints no floats (`tests/test_web_stack.py`: its task's small stack ran out over one).
- `make test-page`: the web page's script (`tests/test_page.mjs`).
- `make test-markers` draws every aircraft shape on a sheet (`tests/build/markers.png`); CI keeps it with each run.
- `make emblem` draws the emblem (`components/skyscope/emblem.h`) as the Skyscope's own code does, on a sheet to look at
  (`tests/build/emblem.png`), and writes `docs/emblem.svg` and the web page's copy (`tests/build/emblem-page.svg`,
  pasted into `page.h` after a change).

## Tests against a real Skyscope

These need a Skyscope on the network running a firmware with the test API (`test_api: true`, the default). Every setting
they change is put back, and they never print the Skyscope's place. While a run goes on, fingers on the glass do nothing
(it says `Test running: touch is off`), so a touch cannot upset it; the run's own touches go through the test API.
The lock ends with the run, or by itself 15 minutes after it was last renewed if the run dies.

All but `test-esp32-public` run against a mock this machine serves (`tests/mock_feed.py`, port 8095, or `PORT=`; each
Skyscope tested at once needs its own). The Skyscope is sent to the mock (it restarts), every request it makes of a public
service goes there, and it is sent back at the end. So a run goes the same way every time and on every board, and
asks nothing of the public services. `tests/mock_services.py` says what the mock answers for each service, and a run
fails on any request the mock did not know. The Skyscope must be able to reach this machine
([under WSL, see below](#a-skyscope-reaching-a-test-server-under-wsl)).

`WAY=portrait`, `landscape` or `both` says which way up the glass is meanwhile; `own` is the panel's own way, nothing
turned. `test-esp32-full` goes through everything both ways unless told one, which takes twice as long; the others keep
to the panel's own. Only a board whose file names an `lvgl: rotation:` turns its picture (now the dual-band NANO): on
another, `both` says so and goes on with the one way it has, and asking for the other alone fails. A failure names the
way it came in.

- `make test-esp32 DEVICE=<address>`: the page, settings, status and memory, aircraft, the day's tally, its log (CSV
  and JSON) and `/metrics` (clean names, and no restart), airspace, and the glass through
  `/api/touch`: the menu and its keyboard, its switches and the question before a factory reset (never answered
  yes), the Wi-Fi list, firmware, the tour, an aircraft card, swiping between maps, the weather page and radar, the
  brightness strip, and on a Skyscope with a speaker the volume strip and `/api/sound`.
- `make test-esp32-full DEVICE=<address>`: also every map drawn whole, a restart that keeps the settings, and sleep
  and waking: with the screen off, the aircraft still asked for at the pace set and nothing else, and the alerts that
  turn it on (with their sound on a Skyscope with a speaker) or keep it on.
- `make test-esp32-mock DEVICE=<address>`: the mock as a receiver (filters, range, crowded skies, bad entries, and
  every way a feed can fail) and as the update server (installs that must fail leave the firmware as it is). With
  `INSTALL=.esphome/build/skyscope-<board>/build/firmware.ota.bin`, that build is installed from the mock.
- `make test-esp32-soak DEVICE=<address> SOAK=60 CHURN=2`: memory watched for an hour under 80 aircraft, the view
  changed every two minutes, failing on a leak or a restart. `ASLEEP=5` turns the screen off for five minutes after
  each five on, the aircraft still coming meanwhile.
- `make test-esp32-public DEVICE=<address>`: the real public services, asked at a test place (New York JFK), to check
  they still answer as the Skyscope expects. Not repeatable, since the sky and the services change.

## A flight from a calendar, rehearsed

`make rehearsal DEVICE=<address>` shows a flight from a calendar on a real Skyscope, to look at the
box, the map and the calendar's page and to work on them. The Skyscope is sent to this machine (it
restarts), given a made-up calendar with two flights, and follows them as it would real ones. Type a
scene and the flight is there, then goes on by itself at its own speed:

- `before`, `looking`, `gate`, `takeoff`, `climb`, `cruise`, `lost`, `descent`, `landing`, `landed`,
  `gone` and `next` (`list` says what each is), or `all` for every one, with a picture of each.
- `late 17` has it 17 minutes behind the calendar, `late -5` ahead, from this scene on.
- `snap` takes a picture, into `tests/build/rehearsal/<board>/`; `calendar` takes the calendar's
  page as a day, a week and a month.
- `set theme light` tries a setting; `trip {"name": "ABC123"}` puts other words in the box.
- `again` plays the scene once more, after installing a new build too.
- `quit` puts every setting back.

`PLAY=gate,cruise` (or `PLAY=all`) plays those, a picture of each, and ends. From another terminal,
`tools/rehearsal.py --tell cruise` gives the one running a command, so two can work on the same
glass: one at the Skyscope, one at the code.

The maps are the real ones, and the glass can be touched meanwhile. A Skyscope's own calendar is kept
(its address is never shown), unless it is at an `http://` address, which cannot be stood in for.
`landing` shows a real landing, which the Skyscope believes after ten minutes on the ground;
`landed` hands it one at once.

## Pictures

`make screenshots DEVICE=<address>` (`ONLY=streets-dark,radar` for some) takes the pictures in
[screens.md](screens.md) from the Skyscope's own glass, at public airports, never the Skyscope's own place, into a folder
for its board (`docs/screens/p4`, `docs/screens/amoled`). Two Skyscopes can be taken at once, each with its own `PORT`.
A round Skyscope's pictures are round, the corners its glass does not have left clear, so they look right on a page of
any color (`tools/screenshots.py --round` does the same to pictures taken before).

The Skyscope is sent to this machine for every request (the test API's divert, a restart each way). The maps, airspace
and weather are passed on to the real services and are the real ones; everything else is made up here. The aircraft
come as a receiver's, or on the P4 as made-up ADS-B messages handed to its radio (`tests/mock_radio.py`, read back by
the Skyscope's own decoder in the host tests), and as the exchanges' for an aircraft followed; all are credited as
**simulated** on the glass. One of them is NASA 905 with Enterprise, circling the Statue of Liberty, whose card has a
route and a NASA photo (`tools/nasa905.jpg`, public domain) where a Planespotters.net photo goes; the others have
neither. The network-based place Locate offers is the scene's town. The day's tally is set aside for the run, so the
made-up aircraft never count in the real day. It writes `docs/screens.md` and puts every setting back. It needs the
test API and, like the device tests, a Skyscope that can reach this machine.

## A Skyscope reaching a test server under WSL

WSL's default network is a private one behind Windows, which nothing on the network can reach. In
`%UserProfile%\.wslconfig`:

```ini
[wsl2]
networkingMode=mirrored
```

then `wsl --shutdown` and open WSL again: it shares the PC's own address. Windows' firewall for WSL still refuses
connections from the network; in a PowerShell run as administrator, allow the mock's ports (8095, and one more for each
Skyscope tested at once):

```powershell
New-NetFirewallHyperVRule -Name skyscope-mock -DisplayName "Skyscope mock feed" -Direction Inbound `
  -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 8095-8099
```

(A rule made before for 8095 alone: `Set-NetFirewallHyperVRule -Name skyscope-mock -LocalPorts 8095-8099`.)

## Releasing

Maintainers only. Pushing a tag publishes firmware that every Skyscope is offered.

1. `make release-version VERSION=x.y.z` sets `version` in `skyscope.yaml` and commits it.
2. `make release-tag MSG="What changed, in one line"` checks that main is committed and current, builds every board,
   runs the tests and makes the annotated tag `v<version>`. The tag's message is the summary the Skyscope's page shows.
3. `make release` asks, then pushes main and the tag. `.github/workflows/release.yml` builds every board, makes the
   GitHub release and publishes each board's firmware with its own manifest (`tools/release_site.py`).
