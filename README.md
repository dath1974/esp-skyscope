# esp-skyscope

<img src="docs/emblem.svg" alt="The Skyscope emblem: a radar scope whose beam is a propeller" width="120" align="right">

Live aircraft tracking on a small, self-contained ESP32 touch screen. The Skyscope fetches traffic from a public ADS-B
exchange and map tiles from public tile servers, and decodes and draws everything itself: no computer, no app.

<p>
<img src="docs/screens/p4/card.png" alt="Aircraft card" width="24%">
<img src="docs/screens/p4/sectional.png" alt="VFR sectional" width="24%">
<img src="docs/screens/p4/radar.png" alt="Radar scope" width="24%">
<img src="docs/screens/p4/weather-radar.png" alt="Weather radar" width="24%">
</p>

More pictures, each map and page with a word on it, on the P4 4C and the AMOLED 2.41: [docs/screens.md](docs/screens.md).

## What it does

- **Maps**: a radar scope drawn on the Skyscope itself, Esri's gray streets, OpenStreetMap, satellite imagery, the USGS
  topographic map, the FAA's VFR sectional and IFR low and high charts, or a tile server of your own. Every map can be
  drawn dark or light.
- **Airspace** (United States): the FAA's Class B, C and D outlines and runways, drawn as a controller's scope draws
  them.
- **Aircraft** from adsb.fi or adsb.lol, a receiver of your own (readsb, tar1090, dump1090-fa), or on the P4 board an
  RTL-SDR stick plugged into the Skyscope. Each aircraft is drawn as what it is (airliner, helicopter, glider and so on),
  colored by altitude, with labels up to a controller's full data block.
- **Aircraft card**: its type, altitude and speed, its photo from Planespotters.net, its route where adsb.lol knows
  one, and which way to look for it from your place (`NE, 25° up, 8.4 NM, passes 1.2 NM off in 3 min`).
- **Follow an aircraft** anywhere in the world by its registration, callsign or flight number. The
  map moves with it, and over an ocean the Skyscope shows where it is likely to be until it is heard
  again. Its times stay along the bottom of the glass: planned, off, its ETA as it flies, and
  landed. **Flights from a calendar** (Google, iCloud or Outlook) are followed one after another,
  each from a little before it leaves, and the calendar has a page of its own (day, week, month),
  kept beside the map on the 10.1-inch screen.
- **Alerts** along the top of the glass when a watched aircraft comes into range, one squawks an emergency or (if asked)
  one passes close by, with a chime on the P4 board's speaker, and **the
  day's tally** on the glass and the web page: aircraft by the hour, the most common types, today's records, and a log
  to download.
- **Home Assistant** finds the Skyscope by itself: the aircraft in range, each alert, the screen on or off, and on the P4
  board its speaker as a media player.
- **Aviation weather**: the nearest station's METAR, TAF and MOS, the SIGMETs, G-AIRMETs and pilot reports nearby, and
  the NEXRAD radar over any map.
- **On the glass**: tap an aircraft for its card, pinch to zoom, swipe to change the map, long-press for a menu with every
  setting. The Skyscope can sleep at night. It starts with its emblem turning to rest while it joins the network.
- **A map card**: a microSD card keeps the tiles, so maps come back without downloading them again, and the FAA charts
  can be downloaded ahead for use with a slow network or none.
- **Updates itself** from the project's releases, when you press Install.

How each of these works on the glass: [docs/using.md](docs/using.md).

## Hardware

| Board | File |
|---|---|
| Waveshare ESP32-S3-Touch-AMOLED-2.41 (Rev 2.0) | `boards/waveshare-amoled-241.yaml` (the default) |
| Waveshare ESP32-S3-Touch-LCD-2.8B (Rev 1.1, 480 × 640) | `boards/waveshare-lcd-28b.yaml` |
| Waveshare ESP32-P4-WIFI6-Touch-LCD-4C (round, 720 × 720) | `boards/waveshare-p4-lcd-4c.yaml` |
| Waveshare ESP32-P4-NANO with the 10.1-DSI-TOUCH-A (800 × 1280) | `boards/waveshare-p4-nano-101.yaml` |
| Waveshare ESP32-P4-NANO-WIFI6-DB (dual-band) with the 10.1-DSI-TOUCH-A | `boards/waveshare-p4-nano-db-101.yaml` |

Notes on each board, the P4's radio, the map card's wiring, and adding a board: [docs/hardware.md](docs/hardware.md).

## Install

You need [ESPHome](https://esphome.io) 2026.9 or newer (releases are built with the version in the `Makefile`, which
`make firmware-esphome` installs).

```sh
git clone https://github.com/dath1974/esp-skyscope
cd esp-skyscope
esphome run skyscope.yaml          # over USB the first time; add -s board <name> for another board
```

Later builds can go over Wi-Fi: `make firmware-flash DEVICE=<the Skyscope's address>` (with `BOARD=<name>` for another
board).

## First start

1. The Skyscope shows **Set up Wi-Fi**. Press **Choose a network here**, pick your network and type its password on the
   Skyscope's keyboard. Or join the Wi-Fi network **Skyscope Setup** from a phone (a page opens, or go to
   `http://192.168.4.1`), or use Improv from [ESPHome Web](https://web.esphome.io) over USB.
2. The Skyscope joins your network and opens its menu, with its address at the top. Set it up there, or open that
   address in a browser on the same network.
3. Search for a place (an airport, a town) or enter its latitude and longitude, choose a range and a map, and press
   **Save**. The map and the traffic appear within a few seconds.
4. Over its first map the Skyscope gives a short tour of what a finger does there, a touch at a time. **End tour** puts
   it away; the menu's About group has it again.

Every setting is on the web page and in the menu (a long press on the map), and the Skyscope keeps them across restarts
and updates. Tap the map to see the Skyscope's address in the status line at the top.

To start over, **Factory reset** (the menu's About group, the web page, or `make factory-reset DEVICE=<address>`)
erases everything the Skyscope keeps and restarts it as a new Skyscope.

## Updates

Every six hours the Skyscope checks for a new release for its board. Its web page shows it under **Firmware**, with
**Install** and **Check now**. Nothing installs without being asked. Installing takes a minute or two and keeps the
settings, and a download that fails changes nothing.

A build of your own is offered the releases too. To leave them out, remove the `update:` block and the `skyscope:`
block's `update_id` from `skyscope.yaml`.

## The web page and API

The Skyscope serves its settings page at `/` and a small JSON API beside it, for example:

```sh
curl -X POST http://<skyscope>/api/settings -H 'Content-Type: application/json' \
  -d '{"lat": 51.4700, "lon": -0.4543, "range_nm": 15, "map": "dark_gray"}'
```

Every request is listed in [docs/api.md](docs/api.md). The page and the API are open to anyone on your network, as an
ESPHome device's own web server is, unless you set a password for them on the page (the user name is `admin`).

## Data sources

Everything the Skyscope shows comes from free public services. Please keep to their terms; the defaults do.

| Source | What | Terms |
|---|---|---|
| [adsb.fi](https://adsb.fi) | aircraft (the default), an aircraft followed looked up, and on a Skyscope with a radio, the aircraft nearby while its radio's page is open (every 30 seconds) | free for personal, non-commercial use; at most one request a second |
| [adsb.lol](https://adsb.lol) | aircraft, an aircraft followed looked up, and the radio's page's aircraft nearby while adsb.fi waits | open data, ODbL; limits that change with its load |
| [hexdb.io](https://hexdb.io) | an aircraft's route where adsb.lol has none, in a build with `hexdb_routes: true` (the default for now) | free, no key; it publishes no terms, and credits route data (PlaneBase/PlanePlotter, Jim Mason) whose owners ask that it is not copied without their leave: set `hexdb_routes: false` in the `skyscope:` block before giving firmware to others |
| [Planespotters.net](https://www.planespotters.net/photo/api) | an aircraft's photo on its card (optional) | free; each photo shown with its photographer and a QR code to its page there, fetched by the Skyscope as it is shown and never stored |
| [adsb.lol routes](https://api.adsb.lol/docs) | an aircraft's route, for its card and an aircraft followed | ODbL, credited here; built from [Virtual Radar Server's standing data](https://github.com/vradarserver/standing-data) (CC0) |
| [Esri gray canvas](https://www.esri.com) | dark and light gray streets | Esri's terms of use |
| [OpenStreetMap](https://operations.osmfoundation.org/policies/tiles/) | streets | light use only, with a User-Agent and caching (both done) |
| [Esri World Imagery](https://www.esri.com) | satellite | Esri's terms of use |
| [USGS National Map](https://www.usgs.gov/programs/national-geospatial-program/national-map) | topographic | public domain, United States |
| [FAA aeronautical charts](https://www.faa.gov/air_traffic/flight_info/aeronav) | sectional, IFR | public domain, United States; not for navigation |
| [FAA ADDS](https://adds-faa.opendata.arcgis.com) | airspace and runways (optional) | public domain, United States; not for navigation |
| [FAA airports](https://adds-faa.opendata.arcgis.com) | the menu's place search: airports by code or name | public domain, United States |
| [Nominatim](https://operations.osmfoundation.org/policies/nominatim/) | the menu's place search: anything else | at most one request a second, with a User-Agent, none as you type, OpenStreetMap credited (all done) |
| [freeipapi.com](https://freeipapi.com/terms) | the place's **Locate**: the town of the Skyscope's internet address | free, no key, any use; at most 60 requests a minute; asked only when you press Locate |
| [Aviation Weather Center](https://aviationweather.gov/data/api/) | METARs, TAFs, SIGMETs, G-AIRMETs, pilot reports | US government; at most 100 requests a minute, with a User-Agent |
| [Iowa Environmental Mesonet](https://mesonet.agron.iastate.edu) | the GFS MOS, and the NEXRAD radar (optional) | Iowa State University; free, credited on the glass |

A calendar of flights, where one is given, is your own: the Skyscope reads it every half hour at the
address you give, and keeps nothing of it but its flights about now.

An aircraft's route and photo are asked once, when its card is opened (or it is followed); the route is kept for 20
minutes, the photo only while its card is open. The Skyscope asks for aircraft every 10 seconds by default. It keeps to
the limits each exchange announces, waits as long as it is told after a refusal, and meanwhile asks the other
exchange. Tiles are cached in memory and on the map card, and asked for only when a map needs one it does not have.

**Not for navigation.** ADS-B exchanges and the Skyscope's own radio show what receivers hear: aircraft without ADS-B, or
out of a receiver's range, are missing, and positions may be late.

## Development

`make test` runs everything that needs no Skyscope, as CI does; `make firmware` builds the firmware; `make help` lists
every target. The code's layout, the tests against a real Skyscope, and how releases are made:
[docs/development.md](docs/development.md).

## License

MIT, see LICENSE. A firmware image built from it includes ESPHome's GPL-3.0 runtime, so a compiled firmware you
give to others comes under the GPL-3.0 (see NOTICE).
