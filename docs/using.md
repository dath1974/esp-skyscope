# Using the Skyscope

What the Skyscope shows and how to work it from the glass. Every setting here is also on the Skyscope's web page. Back to
the [README](../README.md).

- [Maps](#maps)
- [Aircraft](#aircraft)
- [On the glass](#on-the-glass)
- [The tour](#the-tour)
- [The menu](#the-menu)
- [Zoom and pan](#zoom-and-pan)
- [Changing the map with a swipe](#changing-the-map-with-a-swipe)
- [Following an aircraft](#following-an-aircraft)
  - [Its times](#its-times)
- [Flights from a calendar](#flights-from-a-calendar)
- [The calendar](#the-calendar)
- [Aviation weather](#aviation-weather)
- [Alerts and the day's tally](#alerts-and-the-days-tally)
- [The radio's page](#the-radios-page)
- [Sound](#sound)
- [Home Assistant](#home-assistant)
- [The map card](#the-map-card)

## Maps

- **Radar**: a scope drawn on the Skyscope itself, nothing downloaded, with its glow, bearing lines, range rings and a
  beam that paints the aircraft as it passes, in a phosphor of your choice: green, amber, blue, white, red, violet, or
  any color at all (the color picker in the menu or on the web page). The scope overlay can be switched off, leaving
  the aircraft and the airspace alone on the dark ground, like a controller's bare map.
- **Streets** (Esri's gray maps), **OpenStreetMap**, **satellite** (Esri), the **USGS topographic** map, and the FAA's
  **VFR sectional**, **IFR low** and **IFR high** charts.
- **Custom**: any 256-pixel PNG or JPEG tile server of your own, typed as **Tile server**, which shows once Custom is
  the map chosen. A swipe passes over Custom until a server is set.

One **appearance** switch makes every map dark or light. A map without a dark version of its own is darkened in a way
made for it: the IFR charts swap their paper and ink and keep their colors, the sectional is dimmed, and topo and
OpenStreetMap are inverted with their hues kept. Place names can go over the streets and the satellite map, and range
rings and a compass rose over any map. A new Skyscope starts on the light streets map.

**Airspace** (optional, United States only): the FAA's Class B, C and D outlines and runways, with dashed centerlines
10 NM out from the long runways of towered airports. On the radar they are drawn in the phosphor, over a map in the
charts' blue and magenta. They are built from the FAA's public data, not the maps real ATC scopes use, which the FAA
does not publish.

## Aircraft

Aircraft come from adsb.fi or adsb.lol, a receiver on your network (**Network receiver**: its `aircraft.json`, by the
address you give it), or on the P4 board the Skyscope's own radio, an RTL-SDR stick in its USB port (**USB radio**;
[docs/hardware.md](hardware.md#the-skyscopes-own-radio-esp32-p4)). If the chosen source is unavailable the Skyscope can
fall back to another. The credit at the bottom of the glass names the source, and the status line says how many
seconds ago the aircraft last came in (orange once they are well out of date). A receiver that marks its aircraft as
simulated is credited as **simulated**, so made-up aircraft are never mistaken for real ones.

- **Markers**: each aircraft is drawn as what it is (airliner, wide-body, four-engined, business jet, turboprop, light
  aircraft, helicopter, fast jet, glider, balloon, airship, drone, ground vehicle), or every aircraft as one airplane shape,
  an arrow or a dot. Aircraft are colored by altitude.
- **Labels**: the callsign, the altitude, or the type and speed as well, or a controller's data block (`Scope`): the
  callsign over the altitude, ground speed in tens of knots and the FAA's wake category, as in `350 43 B`. Altitudes
  are in hundreds of feet, as on a controller's scope (`025`, `350`), with an arrow for a climb or descent of 200 ft a
  minute or more.
- **Tracks** of the last few seconds, aircraft gliding smoothly between reports (optional), and the radar beam.
- **No ID**: an aircraft the exchange knows only by an address it made up (written `~2ba403` in its data), not by its
  transponder. In the United States these are mostly TIS-B: an aircraft without ADS-B that the FAA's radar sees and
  broadcasts by a track number. It sends no callsign, so its card has no photo and no Follow key.
- **Watched aircraft** (by registration, callsign or ICAO address) always show, in a color of their own.
- **Filters**: altitude limits, ground traffic on or off, and the most aircraft shown.

## On the glass

- **Tap an aircraft** for its card: type, registration, altitude with its climb or descent rate, speed, heading,
  operator and squawk, and its route where [adsb.lol](https://adsb.lol) knows one (`KJFK to EGLL`, drawn on the map as
  a great circle). A route is shown only when the aircraft is where it would be on that route, since a flight number is
  sometimes moved to another. Where adsb.lol has none, the route comes from [hexdb.io](https://hexdb.io), in a build
  with `hexdb_routes: true` (the default for now; see the README's data sources). Within 60 NM the card says which
  way to look for it from your place: `NE, 25° up, 8.4 NM`, and for one that will pass within 5 NM in the next half
  hour, `passes 1.2 NM off in 3 min` (or `overhead in 3 min`). The angle takes the ground at sea level, as the aircraft's
  altitudes are. Its **Follow** key follows it.

  With **Photos** on (the menu's Aircraft group, or the web page), the card also shows the aircraft's latest photo from
  [Planespotters.net](https://www.planespotters.net), with its photographer under it and a QR code beside it: scan it
  with a phone to open the photo's page, full size. That is what Planespotters.net asks of a Skyscope that shows its
  photos. The photo is fetched as the card opens and let go when it closes; it is never kept on the map card.
- **Tap the map** to see the Skyscope's address and range in the status line.
- **Drag up or down along the right edge** to set the brightness, and on a Skyscope with a speaker
  [along the left edge](#sound) to set the volume.
- **Long-press the map** for [the menu](#the-menu).
- **Pinch or drag** to [zoom and pan](#zoom-and-pan).
- **Swipe along the bottom edge** to [change the map](#changing-the-map-with-a-swipe), or **up from it** for
  [the weather](#aviation-weather).
- **Swipe down from the top edge** for [the day's tally](#alerts-and-the-days-tally).

**At the start** the Skyscope shows its emblem, a radar scope whose beam is a propeller, turning to rest over its name
and version. On the round 4C the scope's rim is the edge of the glass. It lasts four seconds and holds nothing up:
the Skyscope joins its network and fetches its map under it. A tap ends it early.

**Sleep.** The Skyscope can turn itself off after a while without a touch, and at a bedtime every
night, coming back on at a set time or at a tap. While it is off it fetches no map, and keeps asking
for aircraft (**Track aircraft while off**, on to start with) so that alerts still come and Home
Assistant still hears of them: adsb.fi and adsb.lol every **Refresh while off** (a minute to start
with, and never more often than with the screen on), the Skyscope's radio and a receiver on your
network at their usual pace.

- **Wake on alerts** (off to start with): a watched aircraft coming into range or an aircraft
  squawking an emergency turns the screen on and shows the alert, with its sound on a Skyscope with
  a speaker. Untouched, it goes dark again some 20 seconds later. At bedtime, with **Quiet at
  bedtime** on, only a hijack or distress turns it on, and only where **Hijack and distress** lets
  those sound. Without it the Skyscope stays dark and quiet for every alert.
- **On for alerts** (off to start with): while a watched aircraft or an emergency is in range, the screen-off timer and
  bedtime wait; the screen goes dark once the aircraft has gone. A Skyscope an alert turned on stays on as long, too.

**Rotation** is in the settings (the Skyscope restarts to turn). 0° is the panel's own way up and the cheapest to draw,
since every other angle turns each frame (in software; the dual-band NANO's graphics hardware does it).
On the AMOLED 2.41 and the LCD 2.8B, 0° is portrait and 90° landscape; on the round 4C, 0° keeps the USB
ports at the bottom; on the 10.1-inch NANO, 0° is portrait (the dual-band NANO starts at 90°, landscape).

## The tour

The first time a new Skyscope shows its map, a card comes up over it and goes through what a finger does here, one
touch at a time: a tap on an aircraft, a tap on the map, the brightness strip, zoom and pan, a swipe to another map, the
weather, the day's tally and the menu. Each step waits for its touch, says what it did, and goes on once what it
opened is put away. Everything works as usual meanwhile, and a finger on the card's words reaches the map under them.
**Next** goes on without the touch, and **End tour** puts the tour away for good.

To take it again: **Take the tour** in the menu's About group, or **Show the tour on the Skyscope** on the web page. A
Skyscope that was set up before the tour existed is not shown it unasked.

## The menu

A long press on the map (or on the setup screen) opens the menu. At its top are keys for the pages: **Weather** and
**Today's aircraft**, which a swipe opens too, on a Skyscope with a radio, **Radio** ([below](#the-radios-page)), and
with a calendar, **Calendar** ([below](#the-calendar)), and once an aircraft has been followed, **Last flight**,
its times on the map again ([below](#its-times)).
Under them the settings are grouped as on the web page, and rows hide where
they do not apply:

- **Location**: where the Skyscope is, its range, and the station of the weather page.
- **Map**: the map and how it looks. **Map Overlays**: range rings, airspace and the weather radar.
- **Aircraft**: how aircraft are drawn. **Aircraft Filter**: how many, between which altitudes, and
  the watched ones.
- **Alerts**: an alert for an aircraft passing close by ([below](#alerts-and-the-days-tally)).
- **Follow an aircraft**, **Source** (where the aircraft come from, and the radio's gain on a Skyscope with one) and
  **Screen** (brightness, sleep, bedtime, the aircraft
  and alerts while the screen is off, the time zone, units, rotation).
- **Sound**, on a Skyscope with a speaker: the volume, which alerts chime, clicks, and bedtime's quiet
  ([below](#sound)).
- **Network**: the Wi-Fi network and the web page's password.
- **Map card**: what the card is, its space and what is on it, and **Look again**, **Clear tiles** and **Format**
  ([below](#the-map-card)). These act at once, not with Save.
- **About**: the firmware and its updates, the tour, **Restart the Skyscope** and **Factory reset**.

A value between two arrows steps through common choices; a setting that is on or off has a switch; a tap on a value
in a field opens the keyboard. Changes show in the accent color and wait for **Save**; **Cancel** drops them. A value
the Skyscope cannot take is refused, with what it accepts shown under it.

On the 10.1-inch screen the groups stand in columns, three with the screen lying down and two with
it standing up (or with the calendar beside the map). They read down one column and on to the next,
and scroll together. The arrows that turn a page are at the top there, beside **Save**; on the
smaller screens they are at the foot.

- **The keyboard** is laid out as on a phone: the up arrow for capitals, **?123** for numbers and punctuation, arrows
  to move the cursor. Numbers and times get a pad of digits. It fills a small screen; on the
  10.1-inch one it is about the size of a tablet's, in the middle.
- **Phosphor color**, on the radar, shows the scope's color; a tap opens a picker with a swatch for each named
  phosphor and a slider for each of red, green and blue, beside a small scope lit in the color. A tap on a slider's
  number, or on the color written out, types it on the keyboard instead. **Done** takes it back to the menu (a color
  too dark to light the scope is brightened, as the picker says first), still to be saved.
- **Name**, under Location, finds an airport by its code (KJFK, JFK) or name, or anything else
  through OpenStreetMap, when you press **Search**. Pick one of the results, or type a latitude and
  longitude instead. The Skyscope writes Latin letters only, so a place named only in another script
  is left out. **Locate**, beside the hint under the field (or **Search** with nothing typed), asks
  where the Skyscope is, and offers up to two places:
  - **Radio-based location**, on a Skyscope with its own radio: the middle of the aircraft it has heard. It needs six or
    more heard with a position, which can take some minutes. The nearer and the more evenly around the aircraft pass,
    the closer it comes; it says about how far out it may be.
  - **Network-based location**: the town freeipapi.com puts the Skyscope's internet address in, often a town or two
    away, sometimes farther. The Skyscope's address goes to freeipapi.com only when you ask.

  Neither is used until you pick it.
- **Follow an aircraft** takes an aircraft to follow ([below](#following-an-aircraft)); empty stops.
- **Watched** takes aircraft with a comma between: `N12345 red, BAW123 blue` (red if no color is given).
- **Wi-Fi** shows the network the Skyscope is on. A tap lists the networks it knows (up to eight, first choice first)
  and the others in reach, and **Other network** for a hidden one. Known networks can be moved up or down or
  forgotten. Joining one makes it the first choice and restarts the Skyscope to join it. At every start the Skyscope joins
  the first known network in reach, so it can be moved between places. With none in reach it opens **Skyscope Setup**
  after a minute.
- **Time zone** sets the Skyscope's clock: bedtime goes by it, and so do the day's tally (which starts at midnight) and
  the weather's times.
- **Factory reset** erases everything the Skyscope keeps: every setting and the place, the Wi-Fi networks, the web
  password, the day's tally and Home Assistant's key (add the Skyscope there again after). It asks first, then restarts
  as a new Skyscope and opens **Skyscope Setup**. The map card is left as it is. The web page's **Factory reset** and
  `make factory-reset DEVICE=<address>` do the same from a computer.

## Zoom and pan

Two fingers zoom (spread or pinch) and pan (move together), as on a phone; one finger dragged across the map pans it
too. While your fingers move, the Skyscope stretches and shifts the picture it has, so nothing is downloaded. Three
seconds after they lift, it draws the new view properly.

A bar along the bottom shows the range and a 60-second countdown, with **Cancel** and **Save**. **Save** keeps the view
as the place and range; **Cancel**, or the countdown running out, goes back.

The range can be anything from 1 to 5000 NM. The exchanges answer for 250 NM around a point at most, so beyond that
only the aircraft within 250 NM are shown, and the airspace is not. Maps zoom in whole steps, so a pinched map may settle
a little larger or smaller than your fingers left it; the range rings and the aircraft are at the exact range.

While following an aircraft, a pinch or drag works the same way: **Save** keeps the range, and the view goes on following.

## Changing the map with a swipe

Swipe left or right along the bottom edge of the map (its lowest 6 mm) for the next or previous map, in the menu's
order (the custom map only once its tile server is set). The map's name shows large in the middle with a row of dots,
one for each map. Nothing is downloaded until the swipes have stopped for two seconds, so going through several costs
only the last one. A swipe back undoes it.

## Following an aircraft

Type an aircraft in **Follow an aircraft**, in the menu or on the web page, or tap an aircraft and press **Follow**
on its card (**Stop following** there, or an empty field, stops). Name it by its registration (`N7209W`, `G-EUPT`), its
callsign (`BAW286`) or the flight number on a ticket (`BA 286`). Flight numbers are turned into callsigns for the larger
airlines only; for the others, type the callsign. The Skyscope finds the aircraft anywhere in the world. One not in the air
yet is looked for again every two minutes, with `Looking for BA286` in the status line. Following carries on through a
restart or the Skyscope going to sleep.

- **The map moves with it.** When the aircraft nears an edge, the view steps on so the aircraft sits a little behind the
  middle with most of the glass ahead of it. The Skyscope draws each next view ahead of time, so the step is quick. Your
  place is not changed, and the view goes back to it when following stops.
- **Its range** is chosen from its speed, so the map steps on about once a minute: 1 NM for an aircraft at 60 kt, 4 NM at
  250 kt, 7 or 8 NM for an airliner at cruise. Keys down the left edge put it back at that range (**Aircraft**), at the
  range the Skyscope had before (**Own range**), or show the whole route (**Route**, once its route is known).
- **The aircraft around it** are shown instead of those around your place. The followed aircraft is ringed (in blue,
  unless it is watched in another color) and has a label setting of its own (**Its label**, a data block by default).
- **Its track** is its whole flight since it was found, or as many minutes as **Its track** is set to, up to a day.
- **US charts** (the sectional, the IFR charts, topo) give way to the streets map while the view is outside the United
  States. Range rings are not drawn while following, since they measure from your place.
- **Out of reach**: the exchanges hear only what volunteers' receivers on the ground hear, so an aircraft over an ocean is
  lost to them. After a minute without a report the Skyscope carries it on along its course at its last speed, drawn
  faint and labeled `estimated`, until it is heard again.
- **Its route**: the airports it flies from and to, from adsb.lol (or hexdb.io), with the great circle between
  them. This is not a filed flight plan, only the rough way a long flight goes.
- **Following stops by itself** once the aircraft has been on the ground for ten minutes after flying, or out of reach for
  twelve hours. An aircraft at its gate before it flies is waited for.

### Its times

While an aircraft is followed, a box along the bottom of the glass, where an aircraft card opens, has its times:

```
UAL1234  KSFO-KORD
Departure: planned 14:05  ·  off 14:22, 17 min late
Arrival: planned 18:20  ·  ETA 18:31, 11 min late
```

- **Planned** times come from the calendar, for a flight it began following ([below](#flights-from-a-calendar)).
  The free services the Skyscope asks know routes but no timetables, so a flight followed by hand has none: its
  arrival shows its **first ETA** instead, worked out once it had climbed away.
- **Not off yet** says how late it is once its planned departure has passed.
- **Off** is when it took off: its first report in the air after one on the ground. An aircraft already flying when
  found shows **flying by** and when it was found.
- **ETA** is worked out from where it is, its speed over the ground and the far end of its route, with a few minutes
  for the approach. It needs the route (from adsb.lol), and is only as good as the speed it is flying now. While the
  aircraft climbs, that speed would put it hours late: until it levels off, a flight from the calendar is expected as
  late as it left, and one followed by hand has no ETA yet.
- **Landed** is when it was first on the ground; **lost** says when it was last heard, if it was given up.

The box stays after the landing for **Times after landing** (30 minutes, or until dismissed), and a tap dismisses it
sooner. Then a key with a clock, low on the left, brings it back, for **Last flight key** (an hour by default, up to a
week, or always); the menu's **Last flight**, at its top, brings it back at any time. Following another aircraft
begins a new box; one stopped by hand puts its box away at once. The Skyscope keeps the last flight across a restart,
and a factory reset erases it. The web page and Home Assistant (**Last flight**) have the same words.

## Flights from a calendar

Put flights in a calendar and give the Skyscope the calendar's iCal address on its web page
(**Follow an aircraft**, **Flights from a calendar**), and it follows each one by itself: from 30
minutes before it is due to leave (**Followed from**, 0 to 240 minutes), until it has landed, then
the next. A pilot's day of four legs is followed leg by leg.

- **The address.** In Google Calendar, the calendar's settings, **Secret address in iCal format**.
  In iCloud Calendar, share the calendar as a **Public Calendar** and copy its link
  (`webcal://...`). In Outlook, publish the calendar and copy its ICS link. Anyone with the address
  can read the whole calendar, so a calendar of its own for the flights is best. The Skyscope keeps
  the address as it keeps its password: the web page never shows it again (an empty field keeps it;
  **No calendar** forgets it), and a factory reset erases it.
- **Writing a flight.** Its flight number in the event's title (or its place): `UA 1234`,
  `UA1234 SFO-ORD`, `DH DL123`, or the airline's callsign, `UAL1234`, each with the event's start
  and end at the flight's departure and arrival. Flight numbers are understood for the larger
  airlines, as when one is typed to follow. A flight that flies under another callsign than its
  number (a regional airline's, `UA 5123` flown by SkyWest as `SKW5123`, or an airline the Skyscope
  does not know) is written with its callsign or registration in brackets: `UA 5123 [SKW5123]`.
  Events with no flight in them, events all day and canceled ones are passed over. A flight that
  repeats is followed each day it falls, but for the days left out.
- **An airline's crew calendar.** A schedule an airline exports for its crew may write a pilot's
  own flights by number alone (`Flight: 2183 PHX-BOI`) and name the airline only for a deadhead
  (`(DH) Flight: AA2944 BOI-DFW`). Set **Your airline**: its two-character code (`AA`), or the three
  letters its callsigns start with (`AAL`; a regional's, such as Envoy's `ENY`, as its flights fly
  under its own callsign). A number after `Flight` or `Flt`, or one at the start of a title before
  a route (`2183 PHX-BOI`), is then taken as that airline's flight. With no airline set, such a
  flight is listed on the web page but not followed.
- **Times** in any time zone the calendar gives; one in none is taken as the Skyscope's own **Time
  zone**.
- **An aircraft you follow yourself** is never taken over: the calendar's next flight waits until
  you stop. A flight stopped by hand is not begun again.
- **A late flight** is followed until it lands, even past the next flight's time: the next is begun
  then. A flight never found (canceled, or flying under another callsign) gives way to the next one
  when that is due, and is given up two hours after it was due to arrive.
- **The next flight** shows in the status line once it leaves within 12 hours (`Next UA1234 14:05`).
  The web page lists the calendar's flights about now, marks those followed, and says why the
  calendar could not be read where it could not. Home Assistant has it as **Next flight**
  ([below](#home-assistant)).

The calendar is read every half hour, so a flight added or moved is seen well before it leaves; one
that could not be read is tried again in a minute, then less often. Only flights leaving in the next
two days, or landed within the last twelve hours, are kept, and nothing else of the calendar.

## The calendar

The calendar whose address the Skyscope has ([above](#flights-from-a-calendar)) has a page of its own: every
event in it, not only the flights. **Calendar** in the menu opens it, and so does a tap on the status line, where
the next flight shows (but not while the calendar is beside the map already).

- **Day**, **Week** and **Month** along its top choose the view. The arrows step a day, a week or a month back and
  on, and a tap on the title goes back to today. A tap on a day of the month opens that day.
- **Flights** are in the accent color, and the one followed is highlighted and says `(following)`. Events that are
  over are dimmed. A line parts one day from the next, and a fainter one the events of a day.
- **With no calendar yet** the days are drawn all the same, under a notice with the Skyscope's own web address, where a
  calendar's is given. One that could not be read says so there too.
- **What it holds**: the events from five weeks back to nine weeks ahead, read with the flights every half hour.
  A repeating event (a weekly meeting) shows each time it falls, with the weeks left out or moved as the calendar
  has them. Weeks begin on Sunday, and times are on the Skyscope's own **Time zone**.

On the 10.1-inch screen the calendar can stay beside the map instead (**Calendar** under **Screen**, in the menu
or on the web page): a day's, a week's or a month's view along the bottom when the screen stands up, or down the
right when it lies on its side, with the map on the rest. A tap on the status line puts it there, in the view it had
last, and its **Close** gives the map the whole glass again. Its tabs change its view as on the page. The pages
(weather, the day's tally) cover the map's part only, and the calendar stays in view. Turned on or off on the web page
while something else is open on the glass, it waits until that is closed.

## Aviation weather

A swipe up from the bottom edge (or **Weather** at the top of the menu) opens the weather page, for the **Weather
station** set in the settings or, with none set, the nearest one to the place. Its title shows the flight category in
the charts' colors (VFR green, MVFR blue, IFR red, LIFR magenta). Its tabs:

- **METAR**: the latest, as sent and in words.
- **TAF**: a line for each change.
- **MOS**: the GFS MOS, three hours a line (United States stations only).
- **Area**: the SIGMETs and G-AIRMETs within the range (at least 50 NM), and the pilot reports of the last two hours.

The page fetches the weather only while it is open: every ten minutes, and at **Refresh**. Not for flight planning.

**Weather radar** (under **Map Overlays**, in the menu and on the web page) draws the NWS's NEXRAD
composite over any map of tiles, United States only, refreshed every five minutes. **Radar loop**
plays the last hour.

## Alerts and the day's tally

A watched aircraft coming into range, or an aircraft in range squawking an emergency (7500, 7600 or 7700), shows along the top
of the glass for 20 seconds: `N12345 is in range, 8.4 NM NE`. A tap on it opens the aircraft's card. A watched aircraft is
told of again once it has been out of range for ten minutes.

**Aircraft nearby** (the menu's Alerts group, or the web page) adds one more: an aircraft passing
within a distance of the place (2 NM to start with) and no higher than a height (10000 ft), in the
air, once a visit: `SWA4 is close by, 1.2 NM N, 3500 ft`. When several come at once, an emergency
shows before a watched aircraft, and a watched aircraft before one close by.

The Skyscope counts the aircraft within the range of the place (up to 250 NM), from midnight by its clock: how many, by
the hour, the most common types and operators, the most at once, and the day's nearest, highest and fastest. Only the
aircraft around the place count, so none are counted while an aircraft is followed elsewhere.

A swipe down from the top edge of the map (or **Today's aircraft** at the top of the menu) opens the day on the glass:

- three numbers at the top: the aircraft today, those in range now, and the most at once;
- a bar for each hour, with this hour's the brightest;
- today's records, the most common types and operators, and the previous daily totals, each with a bar for its count.

The web page shows the same under **Today in range**, and keeps the latest 400 visits as a log to download (CSV). The
tally is kept over a restart; with a [map card](#the-map-card) in, every visit is also written to it, a file a day in
its `log` folder.

## The radio's page

On a Skyscope with its own radio, **Radio** at the top of the menu opens a page that shows how well the radio hears,
for setting up a stick and its antenna, and for trying one antenna or place against another. The screen stays on while
it is open, so it can be watched while things are moved about.

Along the top are **Close** and **Mark**, the three tabs, and **the gain**: the arrows step it down or up through the
tuner's steps, and **Automatic** hands it to the tuner. A new gain is heard at once and kept, as **Radio gain** in the
menu's Source group and on the web page.

**Hearing**:

- Messages a second, the noise floor, and how many of the aircraft online the radio hears. While the page is open the
  Skyscope asks adsb.fi (or adsb.lol) every 30 seconds for the aircraft in the air within 100 NM. Many listed and none
  heard is a deaf radio; none listed is an empty sky.
- The last minute of messages a second and of the noise floor, as two charts. The noise chart spreads the minute's
  lowest to highest across its height, so a change of a decibel shows. A mark is a line on both.
- **Before and since the mark**: the gain, the noise floor, messages a second, the share of the aircraft online that
  were heard, and the farthest aircraft placed, each averaged over the time before the last mark and the time since.
  Since's figures that are better show in the accent color. Tap **Mark**, change one thing (the stick's place, an
  antenna, a cable), and wait a minute or more: a second-by-second reading swings too much to tell. A new gain marks
  by itself.

**Spectrum**:

- The 2 MHz around 1090 MHz as a line and, under it, a waterfall: the newest line at the top, four a second.
  Interference from something nearby (a clock, a switching supply) is a bright vertical line that stays put; noise
  from everywhere lifts the whole floor. ADS-B itself is short flickers across the middle. The caption gives the floor
  and the strongest peak above it, leaving out the stick's own spike at 1090 MHz.
- **Sample levels**: how loud the samples are, quiet at the left and the stick's limit at the right, with the typical
  and strongest as a share of its range and how many hit its ends (clipped). More than a tenth of a percent clipped
  means the gain is too high or something strong is near; samples that use little of the range leave room to turn
  the gain up.

**Details**: the loudest message of the minute and how far it stood above the noise, the messages in the minute, the
starts of a message found a second (mostly noise: see below), those whose check failed and those from an aircraft not
yet known, positions decoded and thrown out, the farthest aircraft placed, the aircraft online heard within 25, 50 and
100 NM, the samples a second (2 million when the stick keeps up), samples dropped, and USB errors.

Powers are in dBFS, decibels below the loudest the stick can tell. Noise alone finds dozens of "starts" a second, and
about one in ten of those fails its check, so starts and failures alone say little; messages a second, the aircraft
heard of those online, and the farthest placed are what tell one setup from another.

## Sound

The P4 boards (the 4C and the NANO) have a speaker port (a 2-pin MX1.25 connector); with a small speaker plugged in,
the Skyscope has sounds:

- **A chime for each alert**: two notes up for a watched aircraft, one low note for an aircraft close by, and for an
  emergency a sound by its squawk: a klaxon for 7500 (hijack), a falling pair of notes three times for 7600 (lost
  radio), and an emergency locator transmitter's sweep, as heard on 121.5 MHz, for 7700 and any other emergency a
  aircraft reports. Each kind can be turned off. With the screen off they sound only where **Wake on alerts**
  ([sleep](#on-the-glass)) turns it on for them.
- **Clicks** at each tap on a key, a switch or a card (off to start with). A tap on the map itself does not click.
- **The volume**: drag up or down along the left edge of the map, as the right edge sets the brightness. The level
  shows beside the edge, and a short note plays at the volume chosen as the finger lifts. All the way down is silent.
  The menu's **Volume** and the web page set it too.
- **Quiet at bedtime**: with [bedtime](#on-the-glass) on, no sound from **Off at** to **On at** (or, without **On
  again**, until a tap turns the screen on). **Hijack and distress** lets a 7500 or 7700 (or any other declared
  emergency) through; a lost radio (7600) stays quiet, as it is no reason to wake anyone.

The web page's Sound part has buttons to hear each chime at the volume set, whether or not it is on. Home Assistant
gets the speaker as a media player ([below](#home-assistant)) for announcements and anything else it plays, through the
same speaker at the same volume: turn it up or down there and the Skyscope's volume follows, and the other way around.

## Home Assistant

The firmware carries ESPHome's API, so Home Assistant finds the Skyscope on the network by itself. Add it there and Home
Assistant gives it a key of its own. It then has:

- **Aircraft in range**, **Aircraft today**, **Nearest aircraft** (its name), **Nearest aircraft distance** and **altitude**,
  and **Followed aircraft** (looking, live, lost, landed or gave_up).
- **Follow an aircraft**, the aircraft followed, as the web page's field: set it to a registration,
  callsign or flight number to follow one, empty to stop. An automation can follow flights from a
  calendar of Home Assistant's own this way.
- **Next flight**, the calendar's next flight and when it leaves on the Skyscope's clock
  (`UA1234 Tue 14:05`), empty for none ([above](#flights-from-a-calendar)).
- **Last flight**, the last flight followed and its times, as the box on the glass says them
  ([above](#its-times)), empty for none.
- **Alert**, an event of type `watched`, `emergency` or `overhead` (an aircraft close by) for each alert, with its words
  in **Last alert**: an automation can send them to a phone.
- **Speaker**, on the P4 boards: a media player for announcements (text to speech) and media, whose volume is the
  Skyscope's ([above](#sound)).
- **Screen**, to turn the screen off and on, and **Brightness**.
- **Firmware**, the update the web page offers.

A Skyscope never added to Home Assistant carries on as before. A firmware of your own without any of this: remove the
`home_assistant:` line from `skyscope.yaml`'s packages.

## The map card

Every board has a microSD slot. With a FAT32 card in it, every map tile the Skyscope fetches is kept on the card, so a
map seen once comes back without downloading it again, even after a restart. Each map's tiles are kept as long as its
terms allow, and fetched again after that. The Skyscope keeps its tiles in a `tiles` folder and its
[log](#alerts-and-the-days-tally) in a `log` folder, and leaves everything else on the card alone.

The menu's **Map card** group, and the web page's, show what the card is (its maker, name and kind, when it was made,
and how fast the Skyscope talks to it), its space as a bar in four parts (the Skyscope's tiles, its log, everything else
on the card, and free), and what the Skyscope keeps on it map by map: so many sectional tiles taking so many megabytes,
and so on. That count goes through the card a file at a time in the background when the menu or the page opens, and
only if tiles were written since the last one; until it is done the last count shows. The menu also shows a download
under way, with **Stop**.

On the web page, **Map card** can also **download an area ahead of time**: the sectional,
the IFR charts or the USGS map, around the place, up to 250 NM, every zoom down to the one chosen. The page estimates
the size and time first (a 100 NM sectional is about 950 tiles, 52 MB of the card and a quarter of an hour). The
download carries on while the screen is off and after a restart. Only these maps can be downloaded ahead: they are
works of the United States government, free to copy, while OpenStreetMap and Esri ask that their tiles are fetched
only as they are looked at.

**Format** (the page's **Format the card**) formats it FAT32 whatever its size, with no computer (cards over 32 GB
come as exFAT); it erases everything on the card. **Clear tiles** (**Clear the Skyscope's tiles**) deletes only the
Skyscope's own, a few at a time in the background, and leaves its log. Both ask first, in the menu and on the page.
**Look again** looks for a card put in since the start.
