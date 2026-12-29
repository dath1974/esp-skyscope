# The web page and API

The Skyscope serves its settings page at `/` and a small JSON API beside it. Both are open to anyone on your network, as
an ESPHome device's own web server is, unless a password is set (**Password for this page** on the page, or **Web
password** in the menu's Network group): then the page and every request ask for it, as HTTP Basic with the user name
`admin`. Back to the [README](../README.md).

```sh
curl -X POST http://<skyscope>/api/settings -H 'Content-Type: application/json' \
  -d '{"lat": 51.4700, "lon": -0.4543, "range_nm": 15, "map": "dark_gray"}'
curl -u admin:<password> http://<skyscope>/api/stats    # with a password set
```

## Requests

| Request | What it does |
|---|---|
| `GET /api/settings` | every setting, but the password and the calendar's address: `password_set` and `calendar_set` say whether there is one |
| `POST /api/settings` | changes the settings given in a JSON object, leaving the rest. A wrong value answers 400 with `{"error": "<key>"}` and changes nothing. `{"follow": "BAW286"}` follows an aircraft, `{"follow": ""}` stops; `{"password": "..."}` sets the password, `{"password": ""}` removes it; `{"calendar_url": "https://..."}` (or `webcal://`) sets the calendar of flights to follow, `{"calendar_url": ""}` forgets it; `{"calendar_airline": "AA"}` (or an ICAO code, `"AAL"`) takes a flight the calendar names by number alone as that airline's; `{"calendar_panel": "week"}` keeps the calendar beside the map on a big glass (`off`, `day`, `week` or `month`); `{"flight_box_min": 30}` keeps a flight's times on the glass that long after it lands (0 until dismissed), `{"flight_key_min": 60}` the Last flight key that long after (0 always); `{"tour": true}` shows the tour on the glass again |
| `GET /api/status` | how the Skyscope is doing ([below](#get-apistatus)) |
| `GET /api/aircraft` | the aircraft of the last report |
| `GET /api/stats` | what the Skyscope has seen in its range today ([below](#get-apistats)) |
| `GET /api/log` | the latest visits of aircraft to the range (up to 400), as CSV; `?format=json` for JSON, newest first |
| `GET /metrics` | for Prometheus: aircraft in range and today, memory, sockets, the loop, the feed and the tile cache |
| `GET /api/firmware` | the version running, the newest release, an install's progress, and the manifest it asks (`source`) |
| `POST /api/firmware` | `{"check": true}` asks for the newest release again; `{"install": true}` installs it |
| `GET /api/networks` | the Wi-Fi networks the Skyscope knows, first choice first: their names only, never a password |
| `GET /api/card` | the map card: mounted or why not, its size and free space, tiles read, written and failed, old tiles still being deleted, whether it needs formatting (`unformatted`) or is being formatted (`formatting`), and the download in progress. With a card in: what it says of itself (`about`: `maker` where known, `name`, `kind`, `made`, `mhz`, `lines`) and what the Skyscope keeps on it as last counted (`kept`: `counted`, `counting`, `tiles`, `tiles_kb`, `logs`, `log_kb`, and `maps`, each `{"map", "label", "tiles", "kb"}`, the largest first; sizes in whole clusters) |
| `POST /api/card` | the map card's actions ([below](#post-apicard)) |
| `POST /api/sound` | `{"cue": "watched"}` plays a sound on the Skyscope's speaker at its volume, whether or not that sound is on: `watched`, `hijack` (7500), `lost_radio` (7600), `distress` (7700 and any other emergency), `overhead`, `click` or `level` (the volume's note). 400 for a cue it does not know, 404 on a Skyscope without a speaker. Nothing plays at volume 0 |
| `POST /api/reboot` | restarts the Skyscope |
| `POST /api/reset` | `{"factory": true}` erases everything the Skyscope keeps (every setting, the Wi-Fi networks, the password, the day's tally, Home Assistant's key) and restarts it as a new Skyscope on its setup network; the map card is left as it is. Any other body answers 400 and erases nothing |
| `POST /api/debug` | for measuring only, never stored: `{"planes": false}` hides the aircraft |

With the screen off: `sleep_poll` (the aircraft still asked for, on to start with), `sleep_refresh_s` (10 to 900
seconds between adsb.fi's or adsb.lol's reports meanwhile, 60 to start with; never more often than `refresh_s`; the
radio and a receiver keep their pace), `alert_wake` (a watched aircraft or an emergency turns the screen on, with its sound;
at bedtime only what sounds through `quiet_bedtime`) and `alert_awake` (the Skyscope kept on while one is in range).

The alerts and the sound are `overhead` (an aircraft close by, on or off), `overhead_nm` (1 to 20) and `overhead_ft` (500
to 60000); `volume` (0 to 100, the speaker's, Home Assistant's media player's too), `sound_watched`,
`sound_emergency`, `sound_overhead`, `clicks`, `quiet_bedtime` and `distress_always` (a hijack and distress still
sound at bedtime; a lost radio does not). The sound's keys are kept on every Skyscope, but do something only on one with
a speaker.

The radio's gain is `radio_gain`, in tenths of a dB from 0 to 496 (49.6 dB), or -1 for the tuner's own; a gain between
two of the tuner's steps is taken as the next one up. It starts as the board file's `gain`, and on a Skyscope with a
radio a change is heard at once.

The radar's phosphor, `tint`, is one of `green`, `amber`, `blue`, `white`, `red` and `violet`, or any color as
`"#rrggbb"`. The Skyscope answers with the name where the color is a named one's; a color too dark to light the scope
comes back brightened, its hue kept.

A watched aircraft in the settings is `{"id": "N12345", "color": "red"}`. The Skyscope also accepts the British spelling,
`"colour"`, which older firmware saved its settings with.

### GET /api/status

- **Network and memory**: Wi-Fi, free memory, rotation.
- **Aircraft**: how many, where they came from (`feed_source`, and `feed_simulated` for a receiver's made-up aircraft),
  and the feed's last error.
- **The map**: how far it has drawn, the tile cache (`tile_cache`: tiles and KB held, fetched, and from the cache), and
  how long the map takes (`tile_times`: each step's `count`, `mean_ms` and `most_ms`, and the last map's
  `last_frame_ms`).
- **Overlays**: the weather radar's scan shown (`radar_scan`), and the airspace shown (areas, runways, bytes, last
  error, and `airspace_kept` when it came from flash).
- **Following** (`follow`): what was asked, its `state` (looking, live, lost, landed or gave_up), the status line's
  words, and once found the aircraft's hex, callsign, registration, position, whether that is `estimated`, and seconds
  since it was last heard.
- **The calendar** (`calendar`, while one is set; never its address): `read_s`, seconds since it was
  last read (-1 not yet), `error` from the last reading ("" when it was read), `events` in it, `entries`
  (how many of them fall about now, for the calendar's view, each time a repeating one falls),
  `following` (true while the aircraft followed is the calendar's), and `legs`, its flights about
  now, earliest first: each `flight`, `departs` and `arrives` (Unix seconds), `when` it leaves on
  the Skyscope's clock (`Tue 14:05`), `known` (false for a flight whose callsign cannot be told,
  which is not followed: an airline's the Skyscope does not know, or a number alone, `2183`, with no
  `calendar_airline` set) and `begun`.
- **The last flight followed** (`trip`, once there is one; [its times](using.md#its-times)): `asked` (as it was
  asked to be followed), `name` (its callsign once found), `from` and `to` (its route's airports), its times in Unix
  seconds, 0 for none: `planned_out` and `planned_in` (the calendar's), `first_eta`, `off` (when it took off, or with
  `off_found` when it was found already flying), `eta` and `on` (when it landed, was last heard or was stopped); `end`
  (`flying`, `landed`, `lost` or `stopped`); the box's words, `title`, `departure` and `arrival`; and whether the box
  (`box`) and the Last flight key (`key`) are on the glass. Sent to a test's mock, the Skyscope keeps no flight's
  times in flash, and shows none from before.
- **The speaker** (`speaker`: true on a Skyscope with one; absent otherwise).
- **A big glass** (`big_glass`: true where the calendar can stay beside the map, the 10.1-inch screen).
- **The radio** (`radio`, P4 only): what it is doing, messages a second and in all, errors mended and checksums failed,
  aircraft heard and placed, samples dropped, its gain and noise floor.
- **The map card** (`card`), as `GET /api/card`.
- **Timing**: frames (drawing, waiting for the panel, sending), the LCD 2.8B's panel refills (`refills`), slow frames
  by what the worker was doing, and reports on the loop and the worker.

### GET /api/stats

The aircraft within the range of the place (up to 250 NM), since midnight by the Skyscope's clock, told apart by their
transponders' addresses; only reports around the place count, none while an aircraft is followed elsewhere. The tally is
kept over a restart.

- `date`, `planes`, `visits` (an aircraft heard again after ten minutes away is a new visit), `in_range` now, `busiest`
  (the most at once), `watched` and `emergencies` (visits that raised an alert).
- `hours`: the aircraft first seen in each hour, 0:00 to 23:00.
- `types` and `operators`: the most common, each `{"name", "count"}`.
- `closest_nm`, `highest_ft`, `fastest_kt`: the day's records, each `{"name", "value", "at"}` (Unix seconds).
- `days`: the aircraft of the last 14 days, today's last.

A line of the log (and of the card's own, a file a day in its `log` folder) is a visit: when it began and ended (the
Skyscope's local time), the aircraft's hex, callsign, registration, type and operator, its nearest to the place (NM, or km
on a Skyscope set to metric), its lowest and highest altitudes, and whether it was watched or squawked an emergency.

### POST /api/card

An area is `{"map", "lat", "lon", "radius_nm", "z_max"}`, its map one of `sectional`, `ifr_low`, `ifr_high` or `topo`.

| Body | What it does |
|---|---|
| `{"estimate": area}` | the tiles an area takes, its megabytes to download (`mb`) and on the card (`card_mb`), and the card's free space |
| `{"download": area}` | downloads the area |
| `{"stop": true}` | stops the download |
| `{"mount": true}` | looks for the card again |
| `{"clear": true}` | deletes the Skyscope's tiles |
| `{"format": true}` | formats the card FAT32, erasing it |
| `{"count": true}` | counts what the Skyscope keeps on the card again, if tiles were written since the last count |

## Test endpoints

These are for the tests and the pictures. A build with `test_api: false` in the `skyscope:` block leaves them out,
along with the `source` field and the network changes.

| Request | What it does |
|---|---|
| `POST /api/networks` | `{"move": [i, step]}`, `{"forget": i}` or `{"join": {"name", "password"}}` (no restart) |
| `POST /api/touch` | a touch anywhere on the glass (the calendar beside the map too) at the Skyscope's own coordinates: `{"gesture": "tap", "x": 200, "y": 300}`, or `"hold"` (with `"ms"`), or `"drag"` to `"x1"`, `"y1"` |
| `GET /api/ui` | what the glass shows: the status line, an aircraft card, an alert along the top, the brightness and the volume (each as a finger drags it), the menu and its keyboard (with the map card's lines in `card`, and `ask`, the question before a restart or a factory reset), the tour's card (`tour`: its `step`, whether its touch was `done`, its words and keys), whether a factory reset is under way (`resetting`), the map a swipe went to, the weather page, the day's tally (`today`: its `line`, its three numbers in `stats`, its `lines` and its hours' `bars`), the calendar's page and the one beside the map (`calendar` and `calendar_panel`: the `view`, its `title`, how many `rows` its body has, the `notice` over it (no calendar configured, or one not read) and its keys `tabs`, `today` and `close`), whether a tap on the status line opens the calendar (`status_opens_calendar`) and where the line is (`status_at`), the map's part of the glass (`width`, `height`) and the whole glass (`screen_width`, `screen_height`), the radio's page (`radio_page`: the `tab` shown, its `line`, `tiles` and `gain`, the charts' captions `messages` and `noise`, the messages chart's `message_bars`, the line over the table of before and since the mark (`compare`) and the table's rows (`table`), the Spectrum tab's captions `spectrum`, `levels` and `levels_hint`, whether it has a `waterfall`, the Details tab's `rows`, and its keys `close`, `mark`, `tabs`, `down`, `up` and `auto`), whether the screen is off (`asleep`) and whether an alert turned it on, untouched since (`woken_by_alert`), the alerts taken since the start (`alerts`) and, with a speaker, the sounds played (`cues`) and the last (`cue`), whether the emblem of the start is still up (`splash`) and how the last one ran (`splash_frames`, and `splash_gap_ms`, its longest wait between two frames), and where each aircraft is |
| `GET /api/screenshot` | what the glass shows, as a BMP of its own pixels (16-bit RGB565, the Skyscope's way up) |
| `POST /api/test` | `{"divert": "http://<host>:<port>"}` sends every request to a public service to that server instead (as `/<server>/<path>`), from the restart it makes until power off or `{"divert": ""}`. `GET /api/status` says where (`divert`). `{"lock_touch_s": 900}` takes no notice of fingers on the glass for 900 seconds (and over a restart), so a touch cannot upset a test, while `/api/touch` goes on; the glass says so, and `{"lock_touch_s": 0}` ends it. `GET /api/status` says how long is left (`touch_locked_s`). `{"splash": true}` shows the emblem of the start again. `{"trip": {...}}` puts made-up times in the last flight's box, only while the Skyscope is sent to a mock (`divert`), and none of it is kept: `asked`, `name`, `from`, `to`, `end`, `off_found` and the times `GET /api/status` has in `trip`, with `box_until` and `key_until` (how long the box and its key show); all but `off_found` are needed. `{"screen_off": true}` turns the screen off, as Home Assistant does, and `false` on again. `{"tally": "aside"}` puts the day's tally aside and counts in a fresh one that is never kept (in flash or the card's log), until `{"tally": "back"}` or a restart brings the real one back. On a Skyscope with a radio, `{"radio": ["8D4840D6202CC371C32CE0576098", ...]}` hands it made-up Mode S messages in hex, as if it heard them, and answers how many it took (`heard`); while they come the radio counts as listening and its aircraft are credited as **simulated radio** |
| `POST /api/bench` | `{"runs": 3}` times decoding and drawing every tile of the map shown, each way of drawing in turn. `GET /api/bench` says whether it is `busy` and gives the `result` |
