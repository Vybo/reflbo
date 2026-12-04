# reflbo

Firmware for the Waveshare [ESP32-S3-RLCD-4.2](https://docs.waveshare.com/ESP32-S3-RLCD-4.2): a battery-powered desk display with an always-on 4.2″ reflective screen. It shows dashboards like a watch face: the time, your room's climate, the weather and air quality, the sun, a rain radar, the aircraft overhead, your solar panels' forecast and the house's energy. Between updates it sleeps, with Wi-Fi off.

<p align="center"><img src="docs/images/panel/hero.png" width="820" alt="Four dashboards: a large clock with the date, indoor temperature, humidity, the moon and the battery; the current weather with today's forecast and the next hours; a rain radar map of Czechia; a flight radar with aircraft around Brno"></p>

**Status:** version 0.1.0-dev. Milestones M0 to M8 are built: dashboards and presets, the on-device menu, Wi-Fi with a web configurator, syncing, weather and air quality, both radars, layouts of your own down to the status bar's size, the solar forecast with the house's energy, presets that join the auto-cycle only at the hours you choose, live values from your Windows PC with charts, bars, rings and gauges for any number, and Home Assistant through MQTT: the device's sensors, preset, buttons and a message in HA, and HA's values on the dashboard. Audio and microSD come after. The **[user guide](docs/guide.md)** describes every feature.

## Features

- **Dashboards.** Nine layouts and up to 16 presets. KEY switches them, an auto-cycle steps through them, each within its own hours if you like (sunrise to sunset, say), and a schedule changes them by the time of day or turns the screen off for the night.
- **Your own layouts.** Split the screen into up to 24 cells, as small as the status bar, on the web page, with a live preview drawn by the device.
- **Indoor climate.** Temperature and humidity with their trends, the dew point, and the day's low and high.
- **Weather and air.** From [Open-Meteo](https://open-meteo.com): now, today, the next hours and days, rain in the next 2 hours, air quality, PM2.5 and PM10, UV and pollen. Sunrise and sunset are computed on the device.
- **Weather radar.** Rain from ČHMÚ, or RainViewer outside its area, on a built-in world map, with the last hour as a loop.
- **Flight radar.** Aircraft from adsb.fi around a point you choose, with the nearest one's route.
- **Solar.** Your PV system's forecast for the day from Open-Meteo through the device's own model (no account), Forecast.Solar or Solcast, with a chart; the house's energy now from SolaX Cloud: solar output, the grid, the house, a home battery and today's totals.
- **Your PC's sensors.** A small Windows tray app, [reflbo-stats](https://github.com/Vybo/reflbo-stats-win), reads HWiNFO Pro and streams the sensors you pick, a value a second; when a sync finds the PC on, the device can stay online and show a PC preset, and your dashboards come back when it sleeps.
- **Home Assistant.** Through an MQTT broker, the device appears in HA by itself: its sensors, preset, buttons, settings and a message to show. HA's values show on the dashboard, and a blueprint chooses in HA which entities, and where:

  [![Open your Home Assistant instance and show the blueprint import dialog with a specific blueprint pre-filled.](https://my.home-assistant.io/badges/blueprint_import.svg)](https://my.home-assistant.io/redirect/blueprint_import/?blueprint_url=https%3A%2F%2Fgithub.com%2FVybo%2Freflbo%2Fblob%2Fmain%2Fha%2Fblueprints%2Freflbo_fields.yaml)
- **Charts, bars, rings and gauges.** Any number can show as a history chart (10 s to 24 h), a bar, a ring or a gauge, slot by slot.
- **Only what you use.** Each step of the sync can be switched off, so services you don't use cost no requests.
- **Battery first.** Wi-Fi only for a sync, once a day by default; light sleep between the minute updates; a battery gauge that can learn its cell.
- **Accurate time.** NTP to the millisecond, a trim for the clock chip's drift, and time zones with daylight saving.
- **Set up from a phone.** The device's own Wi-Fi with a QR code, then a password-protected web configurator: presets, sync, location, radars, firmware updates with rollback, backup and restore.
- **Two buttons.** KEY and BOOT drive everything, including an on-device menu, in English, Czech or Polish.
- **Checkable without the device.** Every screen renders on the host, golden images guard each layout, and the USB console takes screenshots.

## Gallery

<table>
<tr>
<td><img src="docs/images/panel/indoor.png" width="400" alt="A grid of temperature 23.4 °C rising, humidity 45 %, dew point 10.8 °C, today's low and high, and 8.5 days of battery left"><br>Indoor climate in the Grid layout</td>
<td><img src="docs/images/panel/air.png" width="400" alt="A grid of air quality 38 fair, PM2.5, pollen, grass pollen, sunrise and sunset, and three days of forecast"><br>Air quality, pollen, the sun and the days ahead</td>
</tr>
<tr>
<td><img src="docs/images/panel/split-weather.png" width="400" alt="A split layout: the weather now, today and the next hours, temperature and humidity"><br>A layout of your own, split on the web page</td>
<td><img src="docs/images/panel/weather-rain.png" width="400" alt="The Weather layout with rain from 21:45 in the next two hours"><br>Rain in the next 2 hours</td>
</tr>
<tr>
<td><img src="docs/images/panel/solar.png" width="400" alt="The Solar layout: 27.4 kWh forecast today, now, the peak and what is still to come, the day's chart, and the next two days"><br>Today's solar forecast, with what was produced so far</td>
<td><img src="docs/images/panel/energy.png" width="400" alt="The Energy layout: solar output flowing to the grid, the home and a charging battery, with today's totals"><br>The house's energy now, from SolaX Cloud</td>
</tr>
<tr>
<td><img src="docs/images/panel/pc.png" width="400" alt="The PC layout: four charts of the last 60 s, CPU load 55 %, CPU 69 °C, GPU load 94 %, GPU 65 °C, and bars for RAM, VRAM and the network"><br>Your PC, live, from HWiNFO</td>
<td><img src="docs/images/panel/classic-visuals.png" width="400" alt="The Classic layout with the indoor temperature as a chart, the humidity as a ring, the panels' power as a gauge and the battery as a bar"><br>Any number as a chart, ring, gauge or bar</td>
</tr>
<tr>
<td><img src="docs/images/panel/menu.png" width="400" alt="The menu: Presets, Wi-Fi, Sync, Time, Display, Sensors and Info"><br>The menu, driven by two buttons</td>
<td><img src="docs/images/panel/config.png" width="400" alt="Wi-Fi setup with a QR code, the device's network name, its password and its address"><br>Wi-Fi setup: scan the code with a phone</td>
</tr>
</table>

The web configurator, on a phone:

<p><img src="docs/images/web/status.png" width="200" alt="The Status page with the screen's image and the device's facts"> <img src="docs/images/web/presets-edit.png" width="200" alt="The preset editor with a live preview of a split layout"> <img src="docs/images/web/sync.png" width="200" alt="The Sync page: the last sync's steps and the schedule"> <img src="docs/images/web/radar.png" width="200" alt="The Radar page with the weather radar's preview"> <img src="docs/images/web/solar.png" width="200" alt="The Solar page: the forecast's source and the roof"></p>

The images are the firmware's own output: the panel images are its golden renders, pixel for pixel what the device draws, and the web pages ran against a demo device using the same renderer.

## Hardware

The Waveshare ESP32-S3-RLCD-4.2 and an 18650 cell; nothing to solder. An ESP32-S3 with 16 MB flash and 8 MB PSRAM, the ST7305 reflective LCD (400×300, 1-bit), an SHTC3 temperature and humidity sensor, a PCF85063 clock, a charger, and the KEY, BOOT and PWR buttons. The speaker, microphones and microSD slot wait for M9 and M10.

The board has no backup cell for the clock, so it forgets the time when switched off with PWR and fetches it at the next sync. A rechargeable ML1220 on connector J7 would keep it ([AGENTS.md](AGENTS.md) §3.4, gotcha 13).

## Getting started

1. Build and flash (below), or update over the web page once the device runs.
2. Insert a charged 18650, connect USB once to release its protection, and press PWR.
3. On the first-run screen, hold BOOT for 3 seconds. Scan the QR code with your phone, choose a password for the web page, and add your Wi-Fi network.

| Button | Short | Double | Long |
|---|---|---|---|
| KEY | Next preset | Auto-cycle on or off | Menu |
| BOOT | Read the sensors now | Sync mode Always on, or back | Wi-Fi setup (3 s) |

The [user guide](docs/guide.md) has the rest: every layout and field, the menu, the web pages, syncing, the radars, solar, time and power.

## Power

The firmware wakes once a minute to redraw, about 60 ms each time, and turns Wi-Fi on once a day for a sync of 3 to 4 seconds. The stock board's 3.3 V converter is fixed in its forced-PWM mode, though, and draws about 60 mW whatever the firmware does: roughly 9 days on a 3400 mAh cell, an estimate from the measured floor. A board rework, the converter's PS/SYNC pin tied to ground, would remove most of that. Measurements are in [docs/power.md](docs/power.md).

## Documentation

- [User guide](docs/guide.md): every feature, with screenshots.
- [AGENTS.md](AGENTS.md): the developer's guide: status and roadmap, hardware notes, commands, verification and conventions.
- [Design spec](docs/specs/2026-09-25-firmware-design.md): the authoritative design, with every decision.
- [Plans](docs/plans/): how each milestone was built.
- [Power measurements](docs/power.md).
- [The fields blueprint](ha/blueprints/reflbo_fields.yaml): Home Assistant's entities as the device's fields, and where they show.

## Build and flash

Requires ESP-IDF v5.5.5. Setup is described in [AGENTS.md §6](AGENTS.md).

```sh
tools/idf.sh set-target esp32s3   # once per clone
tools/idf.sh build
tools/idf.sh -p /dev/cu.usbmodemXXXX flash
tools/idf.sh exec python tools/devlog.py --cmd version
```

Host tests, golden renders and the web page's tests:

```sh
cmake -S test/host -B build-host -G Ninja && cmake --build build-host && ctest --test-dir build-host
python3 tools/render.py          # every golden render as PNG, in captures/render
python3 tools/docs_images.py     # the panel images in docs/images from the goldens
```

## Roadmap

| Milestone | State |
|---|---|
| M0–M2: toolchain, display, clock, sensors and sleep | Done |
| M3: dashboards, presets, menu, night sleep, Czech | Done |
| M4: Wi-Fi, the web configurator, firmware updates | Built |
| M5: time sync, weather, air quality, the sync schedule | Built |
| M6: weather radar and flight radar | Built |
| M6b: layouts of your own, BOOT double for Always on | Built |
| M6c: smaller split cells, down to the status bar's size | Built |
| M6d: solar forecast and the house's energy (SolaX Cloud) | Built |
| M6e: cycle windows per preset | Built |
| M7: the PC's sensors, with charts, bars and gauges | Built |
| M8: MQTT and Home Assistant | Built and checked with Home Assistant |
| M9: alarms and internet radio | Planned |
| M10: microSD | Planned |

"Built" milestones wait for some of the owner's checks on the board; [AGENTS.md](AGENTS.md#2-status-and-roadmap) lists them.

## Data sources

The device fetches or carries data from these services and datasets:

- Weather, air quality, pollen and the place search: [Open-Meteo](https://open-meteo.com), CC BY 4.0.
- The weather radar: "Data: ČHMÚ, [opendata.chmi.cz](https://opendata.chmi.cz), CC BY 4.0"; outside ČHMÚ's area, [RainViewer](https://www.rainviewer.com).
- The flight radar: aircraft from [adsb.fi](https://adsb.fi), routes from [adsb.lol](https://adsb.lol).
- The solar forecast: [Open-Meteo](https://open-meteo.com) (CC BY 4.0) through the device's own model, or [Forecast.Solar](https://forecast.solar) (CC BY-SA 4.0), or [Solcast](https://solcast.com) (for personal use only, as its terms say).
- The house's energy: [SolaX Cloud](https://www.solaxcloud.com), with your own account's keys.
- The built-in map: borders, coasts and towns from [Natural Earth](https://www.naturalearthdata.com) and airports from [OurAirports](https://ourairports.com), both public domain; more towns inside ČHMÚ's radar area from [GeoNames](https://www.geonames.org), CC BY 4.0.

## Licence

GPL-3.0-only, with an additional permission to link with the libraries ESP-IDF ships without source (Wi-Fi, PHY, Bluetooth): see [LICENSE](LICENSE) and [NOTICE](NOTICE). Third-party material keeps its own licence, listed in [THIRD_PARTY.md](THIRD_PARTY.md). Versions up to commit `c1cf153`, the `stable-*` tags among them, were released under Apache-2.0.
