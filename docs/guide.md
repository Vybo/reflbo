# reflbo user guide

reflbo turns the Waveshare ESP32-S3-RLCD-4.2 into a battery-powered desk display. Its 4.2″ reflective screen is always on and shows dashboards like a watch face: the time, your room's climate, the weather, the sun, a rain radar, the aircraft overhead, your solar panels' forecast and the house's energy.

This guide covers what the firmware does today, version 0.1.0-dev (milestones M0 to M6d). [Coming next](#coming-next) lists what is designed or planned.

The images are the firmware's own output. The panel images are the host build's golden renders, which match the device pixel for pixel. The web pages ran against a demo device that draws its previews with the same renderer. On the device the screen is grey and reflective, lit by the room.

<p align="center"><img src="images/panel/hero.png" width="820" alt="Four dashboards: a large clock with the date, indoor temperature, humidity, the moon and the battery; the current weather with today's forecast and the next hours; a rain radar map of Czechia; a flight radar with aircraft around Brno"></p>

## Contents

- [The device](#the-device)
- [First start](#first-start)
- [Buttons](#buttons)
- [The dashboard](#the-dashboard)
- [Presets](#presets)
- [Your own layout](#your-own-layout)
- [Weather, air and the sun](#weather-air-and-the-sun)
- [Weather radar](#weather-radar)
- [Flight radar](#flight-radar)
- [Solar and the house's energy](#solar-and-the-houses-energy)
- [Your PC's sensors](#your-pcs-sensors)
- [Charts, bars, rings and gauges](#charts-bars-rings-and-gauges)
- [Home Assistant and MQTT](#home-assistant-and-mqtt)
- [The menu](#the-menu)
- [Wi-Fi and the web configurator](#wi-fi-and-the-web-configurator)
- [Syncing](#syncing)
- [Time](#time)
- [Battery and power](#battery-and-power)
- [Languages](#languages)
- [Updates, backup and reset](#updates-backup-and-reset)
- [For developers](#for-developers)
- [Coming next](#coming-next)

## The device

| Part | What it does here |
|---|---|
| ESP32-S3, 16 MB flash, 8 MB PSRAM | Runs the firmware; Wi-Fi 2.4 GHz |
| 4.2″ reflective LCD, 400×300, 1-bit (ST7305) | Always on, readable in daylight, no backlight |
| SHTC3 | Room temperature and humidity |
| PCF85063 | The clock, which also wakes the board |
| 18650 cell holder and charger | Runs the board for days without a cable |
| KEY, BOOT and PWR buttons | KEY and BOOT drive everything; PWR switches the board on and off in hardware |
| Speaker, microphones, microSD slot | Not used yet: audio comes in M9, microSD in M10 |

The firmware sleeps between updates. It wakes once a minute to redraw, every 5 minutes to read the sensors, and once a day to sync over Wi-Fi. Wi-Fi is off the rest of the time.

## First start

1. Insert a charged 18650 and connect USB once, which releases the cell's protection. Press PWR.
2. The first-run screen appears. Press KEY to go to the dashboard, or hold BOOT for 3 seconds to set up Wi-Fi.
3. In Wi-Fi setup the screen shows the device's own network, its password and a QR code. Scan the code with your phone, or join `reflbo-XXXX` by hand, then open `http://192.168.4.1`. Many phones open the page on their own.
4. Choose a password for the web page, 8 to 64 characters. Only a phone on the device's own network can choose it.
5. On the Wi-Fi page, pick your network, type its password and tap Connect. The device tests it beside its own network, saves it and stays on it.
6. Saving the first network starts a sync, which fetches the time, the weather and the air quality. Tap Done when you have finished: Wi-Fi goes off.

<p><img src="images/panel/first-run.png" width="400" alt="The first-run screen: the time over the hints Hold BOOT 3 s to set up Wi-Fi, Hold KEY for the menu, Press KEY to continue"> <img src="images/panel/config.png" width="400" alt="Wi-Fi setup: a QR code to join the device's network, the network name reflbo-bb94, its password and the address 192.168.4.1, closing in 10 minutes"></p>

The device works without Wi-Fi too. It keeps the time with its clock chip, reads its sensors and computes the sun's times. Set the clock in the menu (Time ▸ Set date and time).

## Buttons

The firmware can read KEY and BOOT; PWR is a hardware switch. A press is short, double (two presses within 300 ms) or long (held 1 s). BOOT on the dashboard needs 3 s, so Wi-Fi doesn't come on by accident.

| Where | KEY short | KEY double | KEY long | BOOT short | BOOT double | BOOT long |
|---|---|---|---|---|---|---|
| Dashboard | Next preset | Auto-cycle on or off | Open the menu | Read the sensors now | Sync mode Always on, or back | Wi-Fi setup (3 s) |
| Rain radar | Next preset | Auto-cycle on or off | Open the menu | Play the last hour; outside Always on, sync for a fresh frame | Sync mode Always on, or back | Wi-Fi setup (3 s) |
| Menu | Next item | — | Open or select | Back | — | Close the menu |
| Menu, changing a value | + | — | Save | − | — | Cancel |
| Wi-Fi setup | Switch the QR code | — | — | — | — | Leave setup (1 s) |
| First run | Dashboard | — | Open the menu | — | — | Wi-Fi setup (3 s) |

Short messages confirm what a press did, such as "Preset: Weather". The menu closes by itself after 60 s without a press. During the night (see [Presets](#presets)) any press shows the dashboard for a minute.

<p><img src="images/panel/toast.png" width="400" alt="A dashboard in Czech with a black message box at the bottom: Předvolba: Indoor"></p>

## The dashboard

A dashboard is a layout with a field in each of its slots. Each field draws at the size its slot allows: a number that doesn't fit drops its decimals, then steps down to smaller digits, and text that doesn't fit ends in an ellipsis.

### The status bar

The top 20 pixels show the state of the device. On the left: "Set time" while the clock is lost, a stale mark when a value on screen is old, a globe while a phone is logged in to the web page, a sync mark while a sync runs, and a crossed-out cloud after a scheduled sync failed. In sync mode Always on, a Wi-Fi mark shows whether the device is on your network. A preset can add the time of the last good sync after these marks (Presets ▸ Last sync time): the time for today, the weekday and time for the past week, the date before that; with no mark before it, a cloud with a check goes first. In the middle a preset can show a small clock. On the right are the battery's level, voltage and days left (the level by default), and a bolt while it charges.

<p><img src="images/panel/status-bars.png" width="600" alt="Nine status bars: a small clock with 87 %, 3.92 V and 8.5 days left; a sync running; a failed sync; on the network in sync mode Always on; a phone logged in, a failed sync and the network lost; stale values and a phone logged in; Set time with no battery reading yet; a cloud with a check and 20:03, the last good sync; a failed sync, then Wed 14:05 and the small clock"></p>

### Layouts

| Layout | Slots |
|---|---|
| Classic | A large clock, the date, and four small slots below |
| Grid | Six medium slots, three by two |
| Weather | The weather now, today, the next hours, and two small slots |
| Focus | A large slot and two medium ones |
| Radar | The weather radar, full width |
| Flights | The flight radar, with the nearest aircraft below |
| Split | Your own arrangement of up to 24 cells ([Your own layout](#your-own-layout)) |
| Solar | Today's PV forecast with its chart, and the next two days ([Solar](#solar-and-the-houses-energy)) |
| Energy | The house's energy now as a flow, and today's totals |

<p><img src="images/panel/home.png" width="400" alt="Classic: a large 20:48, Friday 25 September, and below 23.4 °C rising, 45 % humidity, full moon and the battery at 87 %"> <img src="images/panel/indoor.png" width="400" alt="Grid with the clock in the status bar: temperature 23.4 °C rising, humidity 45 %, dew point 10.8 °C, today's low 20.4 °C, today's high 24.1 °C, battery left 8.5 days"></p>
<p><img src="images/panel/weather.png" width="400" alt="Weather: 14 °C, partly cloudy, feels like 12 °C; today 18° and 9° with 60 % rain; the next hours from 21:00 to 07:00; room temperature and humidity"> <img src="images/panel/focus.png" width="400" alt="Focus: a large clock over today's forecast and the next hours"></p>

### Fields

| Field | Shows |
|---|---|
| Time, Date, Week | The clock, the date, the ISO week |
| Moon phase | The phase and its name |
| Holiday, Name day | The day's public holiday or name day, from the language pack |
| Temperature, Humidity | The room, with ↑ or ↓ when it changed by more than 0.5 °C or 3 % in the last hour |
| Dew point, Today's low, Today's high | From the same sensor; the low and high reset at midnight |
| Battery, Battery left | The level (with the voltage and charging state in larger slots) and the days left at the current rate |
| Weather, Today, Next hours, Next days | The forecast: now, today's high, low and chance of rain, 12 hours, 3 days |
| Rain in 2 hours | Eight bars of 15 minutes, and "Dry for 2 h", "Rain from 21:45" or "Rain now · 1.2 mm/h" |
| Sunrise and sunset | The times, the day's length and its change since yesterday |
| Air quality, PM2.5, PM10, UV index | The European air quality index and its band, particles in µg/m³, the UV index and its band |
| Pollen | The strongest pollen today, or alder, birch, grass, mugwort, olive or ragweed alone |
| Rain map | The weather radar, cropped to the slot |
| Forecast now, today, tomorrow, Still to come, Peak | Your PV system's forecast: the output now, the day's totals, what today still brings, the peak and its time |
| Solar forecast | Today's output as a chart, a quarter hour a bar: what was produced so far, and the forecast for the rest |
| Solar, Grid, Home, Home battery | The house now: the panels' output, import or export, the house's use, the battery's charge and power |
| Produced today, To grid today, From grid today, Own use | Today's totals, and the share of the day's output the house used itself |
| Energy flow | The panels, the grid, the house and the battery as icons with arrows |

<p><img src="images/panel/air.png" width="400" alt="A grid of air quality 38 fair, PM2.5 11 µg/m³, pollen moderate grass, grass moderate 6 per m³, sunrise 06:44 and sunset 18:45, and three days of forecast"> <img src="images/panel/sun-uv.png" width="400" alt="A grid at 13:00: the weather, sunrise and sunset with a day of 12 h 1 min, 4 minutes shorter, UV index 5 moderate, today's forecast, PM10 15 µg/m³ and birch pollen none"></p>
<p><img src="images/panel/weather-rain.png" width="400" alt="Weather with rain in the next 2 hours: Rain from 21:45 over eight bars"> <img src="images/panel/rain-map.png" width="400" alt="A grid with the rain map in two cells beside humidity, dew point, today's low and battery left"></p>

### Options

Each preset can draw white on black, show seconds (which wakes the device every second and costs battery), use a 12- or 24-hour clock, and choose what old data looks like: shown with its age, a dash, or nothing. The weather counts as old 2 hours after the next sync was due, and sensor readings after 15 minutes.

<p><img src="images/panel/home-inverted.png" width="400" alt="Classic drawn white on black"> <img src="images/panel/home-stale.png" width="400" alt="Classic with readings three hours old: the stale mark in the status bar and 3 h under each value"></p>

## Presets

A preset is a layout, its fields and its options. The device holds up to 16. It comes with eight:

| Preset | Layout |
|---|---|
| Home | Classic: clock, date, temperature, humidity, moon, battery |
| Indoor | Grid: the room's climate and the battery, with a small clock |
| Weather | Weather |
| Focus clock | Focus |
| Rain radar | Radar |
| Flights | Flights; the cycle visits it only in sync mode Always on |
| Solar | Solar; outside the cycle until you add it. On a new device it comes with a window from sunrise to sunset; a device updated from an earlier version keeps its Solar as it was |
| Energy | Energy; outside the cycle until you add it |

KEY steps through the presets marked "cycle". KEY double starts or stops the auto-cycle, which switches every 10 s to 1 h. A preset chosen by hand stays chosen after a restart.

A preset in the cycle can have a window: the auto-cycle then shows it only between two times of day, on the days you tick. Each end is a time, or sunrise or sunset at the device's location, up to 3 hours before or after (30 minutes before sunset, say). A window from the evening to the morning runs past midnight, so sunset to sunrise covers the night, as does one between two times whose end comes first (22:00 to 06:00). On a day when the sun puts the end before the start, as with 18:00 to sunset in winter, the window stays closed. While a preset's window is closed the auto-cycle steps past it, and when no other preset is open it keeps the one on screen; a preset on screen when its window closes stays until the next step. KEY, the schedule, the menu and the web page still reach it at any time. Until the clock is set, every window counts as open.

The console sets a window too, `preset window solar sunrise sunset-30` (and `preset window solar off`), and `preset list` says whether each window is open now and until when.

The schedule switches presets at set times of day, on chosen days. It can also start a night: the screen goes blank and the device sleeps until the morning time, unless a button wakes it for a minute. Up to 8 entries.

Presets, the auto-cycle and the schedule are edited on the web page, with a live preview drawn by the device.

A preset can move to another device. **Export**, in the preset's editor, saves it as a file named after the preset. **Import…**, under the list, reads such a file and adds the preset after the selected one, with a name of its own, in the cycle; Save keeps it. The device checks the preset first, as it checks any save, and says why if it can't show it.

<p><img src="images/web/presets.png" width="260" alt="The Presets page: Home, Indoor, Weather, My weather (active), Focus clock, Rain radar, Flights and Solar in the cycle, Solar from sunrise to sunset-30, Energy outside it"> <img src="images/web/presets-edit.png" width="260" alt="Editing My weather: a preview with numbered cells, the name, the layout Split and its first split, rows at 3/4"> <img src="images/web/presets-window.png" width="260" alt="Solar's In the cycle: within a window from sunrise until 30 minutes before sunset, every day ticked; below it the time format, the options and the status bar's boxes"></p>

## Your own layout

The Split layout divides the screen under the status bar into rows or columns, at 1/4, 1/3, 1/2, 2/3 or 3/4. Each part can be split again, up to 24 cells of at least 40×20 pixels. Each split's line can be shown or hidden.

The editor shows each cell's size and offers only the fields that fit it. A field draws at the largest size its cell allows: a large clock needs the full width, while a temperature fits anywhere.

<p><img src="images/panel/split-weather.png" width="400" alt="A split layout: the weather now on the left, today and the next hours on the right, temperature and humidity below without a line between them"> <img src="images/panel/split-eight.png" width="400" alt="A split layout of eight cells: the clock, the date, temperature, humidity, the weather, the next hours, the moon and the battery"></p>

Small cells draw a field the way the status bar does. A cell under 90 pixels wide or 40 tall shows it in one line, the icon then the value, or with the icon over the value in a narrow, taller cell; the date shows its weekday over its day. A short cell, under 80 pixels tall, puts the icon beside the value. Before anything is cut, a value gives way: a shorter form, a smaller face, then its unit or its icon. A stale value's age mark appears only where it has room; the status bar's warning stands for it in small cells.

<p><img src="images/panel/split-compact.png" width="400" alt="A split layout of twelve cells: the clock, the date, the weather, temperature, humidity, today, the sun, air quality, pollen, UV, the battery and the moon, each icon beside its value"> <img src="images/panel/split-small.png" width="400" alt="A split layout of 24 small cells, each with its icon over its value"></p>

### Titles

Every slot of a layout, and every cell of a split, can have a title of your own instead of the field's: "Living room" for the temperature, say. It shows wherever the field shows its name, at most 23 bytes: 23 plain letters, fewer with accents, which take two each. Leave it empty for the field's own name.

Small cells show no name. In a split cell, **Always show the title** shows it anyway: on a line above the value when the rest of the cell still fits the field, otherwise beside the value, as in a list of short rows. A cell too small for both shows the value alone. A cell that shows the field's name anyway is unchanged.

<p><img src="images/panel/split-titles.png" width="400" alt="A split layout with titles: Venku over the weather, Praha above the clock, UV index above its level, the sun's times without a title, and two short rows, Dnes beside today's weather and Baterie beside the battery"></p>

All presets' titles share 768 bytes, about 60 titles of ten letters, as the device keeps them through its sleep.

## Weather, air and the sun

Each sync fetches a 3-day forecast and the air quality from [Open-Meteo](https://open-meteo.com), which needs no account. The device keeps them, so the weather stays useful all day after a single morning sync: "now" uses the current conditions for an hour, then the forecast for the hour.

- Weather: the condition and its icon, the temperature and how it feels; today's high, low and chance of rain; 12 hours and 3 days ahead.
- Rain in the next 2 hours, in 15-minute steps.
- Air quality: the European index, PM2.5 and PM10 for the hour; the UV index; pollen, in Europe and in season.
- Sunrise, sunset and the day's length are computed on the device for your location, so they work without Wi-Fi. Near the poles they say "polar day" or "polar night".

Set the location on the web page, by name or by coordinates. The default is Brno.

<p><img src="images/panel/focus-rain.png" width="400" alt="Focus with rain now at 1.2 mm/h and the next hours"></p>

## Weather radar

The Rain radar preset shows rain on a map, from the [Czech Hydrometeorological Institute](https://opendata.chmi.cz) (ČHMÚ) inside its area, Czechia and around, and from [RainViewer](https://www.rainviewer.com) elsewhere. Rain shows at three strengths, as dot patterns from sparse to solid. The map is built in: borders, coasts, towns and airports for the whole world.

A new frame comes with each sync. Its time and source show at the bottom left, inverted once the frame is older than 30 minutes. In sync mode Always on a frame comes every 5 minutes, and BOOT plays the last hour. Outside Always on, BOOT syncs for a fresh frame.

The radar's centre and zoom are set on the web page's Radar page. The rain map also fits in medium and large slots of other layouts.

<p><img src="images/panel/radar.png" width="400" alt="The rain radar over Czechia at 20:40 from ČHMÚ, with Praha, Brno's marker, Olomouc, Ostrava, Wien and Bratislava, and a legend of light, moderate and heavy rain"> <img src="images/panel/radar-loop.png" width="400" alt="The radar loop at 20:15, with a row of progress dots at the bottom right"></p>
<p><img src="images/panel/radar-rainviewer.png" width="400" alt="The rain radar over northern Germany from RainViewer, with Hamburg, Berlin and Amsterdam"></p>

## Flight radar

The Flights preset shows the aircraft around a centre, from [adsb.fi](https://adsb.fi): each as an arrow with its callsign and flight level, inside rings at half the range and the full range. The panel below names the nearest one with its type, altitude, speed, distance and direction, and its route from [adsb.lol](https://adsb.lol).

It runs only in sync mode Always on, while its view is on the screen, as it asks for new positions every 5 to 15 seconds. The range is 10 to 100 km, and the Radar page sets the centre and the filters: the lowest altitude, aircraft on the ground, and how many at most.

<p><img src="images/panel/flights.png" width="400" alt="The flight radar around Brno at 50 km: aircraft BLX204, SIA321, TVS7UZ and BAW15 with their flight levels, towns and rings; the nearest is TVS7UZ, a B38M at 3675 ft and 459 km/h, 22 km south-east, from Brno to Antalya"> <img src="images/web/radar-flights.png" width="260" alt="The Flight radar card on the web page: its preview, the note that it runs only in sync mode Always on, the centre, range and lowest altitude"></p>

## Solar and the house's energy

The Solar preset shows your PV system's forecast for the day, and the Energy preset what the house does with its power right now. Both are set up on the web page's Solar page, and their fields fit in any other layout too.

<p><img src="images/panel/solar.png" width="400" alt="The Solar layout at 13:20: forecast today 27.4 kWh; now 4.06 kW, peak 4.12 kW at 12:45, 10.4 kWh still to come; the day's chart from 6 to 19 h, the morning's bars filled with what was produced, a line for the forecast, the afternoon outlined; Saturday 11.2 kWh cloudy, Sunday 21.4 kWh sunny"> <img src="images/panel/energy.png" width="400" alt="The Energy layout: SolaX at 13:17; solar 3.42 kW flowing to export 1.36 kW, the home 860 W and the battery charging 1.20 kW at 64 %; today produced 16.2 kWh, 6.2 kWh to the grid, 0.6 kWh from it, 62 % own use"></p>

<p><img src="images/panel/weather-solar.png" width="400" alt="The Weather layout with the solar chart of 27.4 kWh in its large slot, today's weather of 18° and 9° with 60 % rain, the energy flow as a row of icons, and below the panels' 3.42 kW and the battery at 64 % charging"></p>

### The forecast

Choose where the forecast comes from:

| Source | Needs | What it gives |
|---|---|---|
| Open-Meteo | Nothing: no account. The default | The sun on your roof's tilt and direction, through the device's own PV model: your panels' kWp, the system's losses (14 % by default) and the inverter's limit. Three days, a quarter hour at a time |
| [Forecast.Solar](https://forecast.solar) | Without a key: one plane. With a key: two | Its own forecast for your planes: hourly for today and tomorrow without a key; with one, finer steps and more days, as the account allows |
| [Solcast](https://solcast.com) | A key and one or two rooftop sites, set up on solcast.com | Its forecast for the sites, which know your roof. A free hobbyist account has 10 calls a day, so the device asks at most every 3 hours with one site and every 6 with two, and keeps the forecast it has in between |

A roof can have two planes, each with its own kWp, tilt and azimuth (0 is south, −90 east, 90 west). The Solar step runs with each sync: the forecast follows the weather's schedule, so the morning sync brings the day.

### The house's energy

The house's energy comes from [SolaX Cloud](https://www.solaxcloud.com), where SolaX inverters report about every 5 minutes. There are two ways in:

- **SolaX Cloud, Developer API**: the Client ID and Client Secret of an application you create at [developer.solaxcloud.com](https://developer.solaxcloud.com), and the region your account is in (Europe, China or India). The device logs in with them and finds your plant and its inverter, battery and meter itself. Today's totals are SolaX's own.
- **SolaX Cloud, Token ID**: for older accounts that have a Token ID on solaxcloud.com's API page, with the registration number on the dongle's label. SolaX sends the totals to and from the grid since installation here, so the device needs a reading within an hour of midnight to start each day's count. Sync mode Always on brings one, and so does a sync time such as 00:05. Without one, the day's totals to and from the grid stay dashes.

A reading comes with each sync, and every 5 minutes in sync mode Always on. A reading counts as fresh for 15 minutes. If the house's reading fails, the Sync page and the Solar page say why, but the sync itself doesn't count as failed: the next reading soon replaces it.

Powers under 1 kW show in watts, as the SolaX app shows them; from 1 kW in kW. With the Developer API, Solar is the app's figure too: what the panels give through the inverter, a few percent under their own DC power. The Energy flow in a small slot uses one unit for all its numbers: W while every power is under 1 kW.

The home battery shows when you set it to show, or by itself when the inverter is a hybrid or a reading has a charge above 0 %. On the Energy layout, arrows show where at least 20 W flow and dotted lines where less does. Own use is the share of the day's output that the house used itself.

### The Solar page

<p><img src="images/web/solar.png" width="260" alt="The Solar page: the PV forecast from Open-Meteo through the device's own model, one roof of 7.2 kWp at 35° tilt and −15° azimuth, losses 14 % and an inverter limit of 6 kW"> <img src="images/web/solar-energy.png" width="260" alt="The house's energy card: SolaX Cloud, Developer API, with its Client ID and Client Secret set, the region Europe, and the home battery on automatic"></p>

Keys, tokens, site ids, Client IDs and Secrets are write-only: the page only says whether each is set, and backups never include them. Check now runs the forecast and the house's reading at once and shows what they brought. The page also shows when the forecast and the reading came, and the SolaX plant the Developer API found.

[Open-Meteo](https://open-meteo.com) is used under CC BY 4.0, Forecast.Solar's data under CC BY-SA 4.0, and Solcast's for personal use only, as its terms say.

## Your PC's sensors

While your Windows PC is on, the device can show its load, temperatures, memory and network live, a value a second. A small tray app on the PC, **reflbo-stats**, reads [HWiNFO](https://www.hwinfo.com) Pro's sensors and serves the ones you pick to the device over your home network. When the PC sleeps or the app quits, your dashboards come back.

<p><img src="images/panel/pc.png" width="400" alt="The PC layout during a session: four charts of the last 60 s, CPU load 55 %, CPU 69 °C, GPU load 94 %, GPU 65 °C, each with its range at the right and 60 s at the bottom left; below, bars for RAM 21.3 GB, VRAM 6.2 GB and the network at 12.4 MB/s; a small monitor in the status bar"> <img src="images/panel/pc-asleep.png" width="400" alt="The PC layout without a session: the charts' labels and baselines, with a box saying PC asleep, since 18:12 and the PC's name"></p>

**Setting it up:**

1. On the PC, run HWiNFO Pro with Shared Memory Support on, and reflbo-stats (its own README says how). Its page, at `http://127.0.0.1:47124` on the PC, lists HWiNFO's sensors: tick the ones you want, give each a short id (`cpu_load`), and optionally a unit, a scale and a range. It shows the token the device needs.
2. On the device's web page, open **PC**: turn PC stats on, enter the PC's address (its name or IP) and the token, and press **Test**. It should say "found" with the PC's name.
3. Choose what happens when the PC is on: **Switch to Always on** keeps the device online for the stream, and **Show preset** switches to a preset (PC by default).

**A session.** A sync finds the PC: the device looks for it at each sync only, so it shows up to one sync interval after the PC wakes (a shorter interval, or sync mode Always on, finds it sooner). Then the readings stream in at the interval you set on the PC page (1 s by default; 250 ms to 10 s). The PC page warns when it is shorter than the panel's frame time, as faster values couldn't show. A small monitor in the status bar says a session runs.

**When it ends.** When the app quits, or the PC sleeps and stays quiet for about 15 seconds, the session ends and gives back what it changed, but only what you haven't changed yourself: the preset from before if the PC preset is still on screen, and the sync mode if it is still the Always on the session set. If you turn Always on off yourself during a session (BOOT double, the menu or the Sync page), the session ends at once. A night from the schedule waits until the session ends, then starts if its end hasn't come. A restart during a session comes back as you left the device.

The built-in **PC** preset fills itself from the first readings the PC sends: the first four as charts, the next three as bars. Your PC readings are fields like any other (`pc.cpu_load`), so they fit in any layout, and the editor lists them while the PC is off.

<p><img src="images/web/pc.png" width="260" alt="The PC page: PC stats on, the PC's address desktop-pc.local and port 47123, the token set, and a reading every 1000 ms"> <img src="images/web/pc-now.png" width="260" alt="The PC page's Now card: the session running with DESKTOP-PC, HWiNFO running, the last message 312 ms ago, sync mode Always on until the session ends, and the seven readings with their ids and units"></p>

`pc status` on the console shows the session; `pc demo on` draws a sample PC without one.

## Charts, bars, rings and gauges

Any number on the device can show as more than its value: in the preset editor, a slot or cell with a numeric field has **Show as**: Value, History chart, Bar, Ring or Gauge. The editor offers only the ones that fit: about 80×40 px for a chart, 60×40 for a gauge, 40×40 for a ring and 60×16 for a bar.

<p><img src="images/panel/classic-visuals.png" width="400" alt="The Classic layout with its small slots as visuals: the indoor temperature as a chart, the humidity as a ring, the panels' power as a gauge from 0 to 7 kW, and the battery as a bar"> <img src="images/panel/visuals.png" width="400" alt="The four visuals side by side: a history chart, a bar, a ring and an arc gauge, each with its value"></p>

- **History chart**: the last 10 s to 1 h from each value, or 2 to 24 h from each minute's low, mean and high. Numbers over the chart show the latest value, the range's ends and the span. The history of the last 24 hours is kept in flash too: saved every hour while something changed, before night sleep and before every restart or update, and back once the clock is set, so a chart goes on after the night, a restart or a power-off (after one, once the first sync sets the clock). The PWR button cuts the power at once, before the device can save: to keep the last hour too, switch off with **Menu ▸ System ▸ Save and power off**, then hold PWR. A gap in the values stays a gap.
- **Bar, Ring, Gauge**: the value between a minimum and a maximum.
- **Minimum and maximum**: left empty, they are the field's own range (a PC reading's from the app), else automatic: a chart's from the values in view, a bar's, ring's or gauge's from 0 to a round number past the value. Powers and energies take their bounds in kW and kWh.

<p><img src="images/web/presets-show.png" width="260" alt="The preset editor: the PC preset's c1 showing CPU load as a History chart, its minimum and maximum left to the reading's own 0 and 100, a span of 60 s and Numbers over the chart ticked"> <img src="images/panel/chart-spans.png" width="400" alt="History charts of 10 s, 60 s, 1 h and 24 h"></p>

## Home Assistant and MQTT

The device can join your [Home Assistant](https://www.home-assistant.io) through an MQTT broker, such as HA's Mosquitto add-on. Home Assistant then finds it by itself (MQTT discovery) and gets:

- its **sensors**: temperature, humidity, battery and charging; Wi-Fi signal, battery voltage and the last sync as diagnostics;
- the **sync's status**: Sync problem (on when any step of the last sync failed), Sync error (which steps and why), Last successful sync and Next sync;
- its **preset** as a select you can change, and **Sync now** and **Next preset** as buttons;
- a **Message** entity: text you send shows as a banner at the bottom of the dashboard until you press KEY, and as the `ha.message` field;
- **device triggers** for KEY and BOOT, short, double and long, for your automations.
- its **settings**, under the device's Configuration: Auto-cycle and its interval, Sync mode and the interval mode's minutes, Quiet hours, the Schedule (with its night sleep), how often the display updates, and a switch for each preset, "In the cycle", to put it in or take it out of the auto-cycle. Layouts stay on the web page.

And the other way round, values from Home Assistant or any device that publishes over MQTT show on the device as fields, `mqtt.<key>`, in any layout: a number as numbers draw, a text or a state in words ("Closed"), a time as the clock shows times ("Sat 06:48").

<p><img src="images/panel/mqtt-grid.png" width="400" alt="The Indoor grid with MQTT fields: Outside 21.5 °C, CO2 612 ppm, Front door Closed, Power 1 kW marked 3 h old, Washer without a value yet, and an empty cell whose key has no mapping"> <img src="images/panel/mqtt-message.png" width="400" alt="The Home dashboard with Home Assistant's message as a black banner along the bottom: Washing machine done. The dryer is free"></p>

**Setting it up:**

1. In Home Assistant, add a login for the device to your broker (for Mosquitto: a Home Assistant user, or a login in the add-on's settings), and make sure the MQTT integration has discovery on.
2. On the device's web page, open **MQTT**: turn it on, enter the broker's address and port (1883), the login, and leave discovery on under `homeassistant`. Save, then **Test connection**: the device must be on your network.
3. The device appears in Home Assistant under Settings ▸ Devices after its next sync.

**A device that sleeps.** The device talks to the broker once a sync, then turns Wi-Fi off. So a preset you choose in HA, a button you press or a message you send arrives at the next sync, and the values it shows are the ones the broker kept: publishers must **retain** their messages (Zigbee2MQTT: `retain: true` for each device), or go through HA's MQTT statestream. In sync mode Always on the device stays connected: commands, values and key presses are live. A setting you change in HA reaches the device the same way, at the next sync, and HA shows the device's own value once it has taken it. Setting Sync mode to Always on from HA keeps Wi-Fi up, a mode meant for USB power; turning it off from HA ends a PC session, as turning it off on the device does. A preset whose cycle window is closed stays out of the auto-cycle even with its switch on. Its sensors in HA expire after twice the sync interval and 10 minutes, so a device that stopped syncing shows as unavailable rather than with old values.

**Fields from MQTT.** On the MQTT page, under **Fields**, each mapping has a key (`outdoor`, used as `mqtt.outdoor` in presets), the topic, optionally a path into a JSON payload (`temperature`), a label and unit, its kind (number, text or time), the decimals, how long a value stays fresh, and for a text the words its states show as (`on` → Open). HA's `unknown` and `unavailable` show as no value. Then pick `mqtt.<key>` for a slot in the preset editor, where the MQTT fields have a group of their own. A number can show as a chart, bar, ring or gauge too (see below); a chart takes a point each time a value arrives.

**Fields from Home Assistant's blueprint.** Instead of mapping topics on the device, you can choose the entities in Home Assistant itself. Import the reflbo fields blueprint:

[![Open your Home Assistant instance and show the blueprint import dialog with a specific blueprint pre-filled.](https://my.home-assistant.io/badges/blueprint_import.svg)](https://my.home-assistant.io/redirect/blueprint_import/?blueprint_url=https%3A%2F%2Fgithub.com%2FVybo%2Freflbo%2Fblob%2Fmain%2Fha%2Fblueprints%2Freflbo_fields.yaml)

Then create an automation from it (Settings ▸ Automations & scenes ▸ Blueprints): pick the device's **Next sync** sensor, the **Entities** to show, and save. Each entity becomes `mqtt.<key>`, the key from its entity id (`sensor.outside_temperature` → `mqtt.outside_temperature`), with its name (without its device's: "Temperature" rather than "Qingping Air Monitor Temperature") and unit; a sensor's state goes as a number, a timestamp as a time, anything else in Home Assistant's own words, in its language ("Open", "Otevřeno").

- **When values go out.** Just before the device's next sync (2 minutes by default; **Lead** changes it), so the sync brings the newest. In sync mode Always on, or Only when asked, each value goes out as it changes.
- **When the list goes out.** When you save the automation, and once Home Assistant has started and every chosen entity exists. The device takes it at its next sync.
- **Overrides.** Per entity id, a `key`, `label`, `unit`, `decimals`, `kind` or `ttl_s` of your own, and `place`: where the field shows, as a value or a visual, up to 4 places:

  ```yaml
  sensor.outside_temperature:
    label: Outside
    decimals: 1
    place:
      - preset: home
        slot: s2
        show: chart
  sensor.co2:
    place:
      - preset: grid
        cell: 3
        show: gauge
        min: 400
        max: 2000
  ```

  A slot is named as the preset editor names it (`s2`), a split preset's cell by its number there. `show` is `value`, `chart`, `bar`, `ring` or `gauge`; a chart covers 24 hours unless `span_s` says otherwise, as values come about once a sync.

On the MQTT page, **From Home Assistant** lists these fields and where they show; they change only in Home Assistant. A field of the page's own with the same key wins, and 32 fields fit in all. In the preset editor a slot Home Assistant fills is read-only. When something doesn't fit (a slot that doesn't exist, a gauge in a cell too small, a list too long) the card says so, and the rest still applies. A slot Home Assistant stops placing is emptied. To remove the fields, empty the automation's Entities and save it; then you can delete the automation.

**When it fails.** A session that fails (no broker, a wrong login) doesn't fail the sync: it shows in Info ▸ MQTT, on the Sync page, and as a crossed-out MQTT mark in the status bar until a session works. The house's energy can come from MQTT too: on the Solar page choose MQTT as its source, then pick a number field from the MQTT page for each of its values (solar, grid, home, battery and its charge, today's counters) and say which way the grid's and the battery's signs go.

<p><img src="images/panel/mqtt-failed.png" width="400" alt="The status bar in sync mode Always on with the Wi-Fi mark and the crossed-out MQTT mark after a failed session"></p>

`mqtt status` on the console shows the settings (never the password), the connection, the last session and every mapped value. The device's own topics are `reflbo/reflbo-XXXX/…`.

## The menu

Hold KEY to open the menu. KEY moves to the next item and, held, opens it; BOOT goes back. A value is changed with KEY (+) and BOOT (−), then saved by holding KEY.

| Section | Items |
|---|---|
| Presets | The active preset, auto-cycle, its interval, the schedule on or off |
| Wi-Fi | Wi-Fi setup, forget networks, reset the web password |
| Sync | Sync now, the schedule, the interval, quiet hours on or off, the steps |
| Time | Set the date and time, 24-hour clock, the time zone |
| Display | How often the dashboard is redrawn (1–15 min), the panel's refresh rate (0.25–8 Hz) |
| Sensors | Temperature and humidity offsets, °C or °F |
| Info | Battery, firmware, device name, IP and MAC address, the last sync, uptime |
| System | Language, restart, save and power off (the charts' history saved, then "Hold PWR now"), factory reset (confirmed by holding KEY) |

<p><img src="images/panel/menu.png" width="400" alt="The menu: Presets, Wi-Fi, Sync, Time, Display, Sensors and Info, with the button hints at the bottom"> <img src="images/panel/menu-time.png" width="400" alt="The Time menu: set date and time 20:48, 24-hour clock on, time zone Europe/London being changed"></p>

## Wi-Fi and the web configurator

The device remembers up to 5 networks and tries the last good one first. It is reachable as `reflbo-XXXX.local`, where `XXXX` comes from its MAC address.

The web page runs on the device and works on a phone. It is up only while you need it: in Wi-Fi setup (hold BOOT for 3 s), or on your network all the time in sync mode Always on. Wi-Fi setup ends with Done on the page, by holding BOOT, or after 10 minutes without use. While a phone is logged in, the screen shows the dashboard, so changes show as you make them.

| Page | What it holds |
|---|---|
| Status | What the screen shows now, the device, the time, battery and sensors, Wi-Fi, the last sync; the password, logging out, restart |
| Wi-Fi | Saved networks; add one from a scan, tested before it is saved |
| Location & time | A place search, the coordinates, the time zone, 12- or 24-hour clock, setting the clock from the phone |
| Sync | The last sync step by step, Sync now, the schedule and quiet hours, the steps, the clock chip's trim |
| Radar | Both radars' centre, zoom or range, and filters, with live previews |
| Solar | The PV forecast's source and roof, the house's energy and its keys, Check now |
| Device | Language, units, sensor offsets and interval, the redraw interval and refresh rate, the battery's calibration |
| Presets | The presets, their editor with a live preview, the auto-cycle and the schedule |
| Firmware | The running version, and updates |
| Backup | Download and restore the settings; factory reset |

<p><img src="images/web/status.png" width="260" alt="The Status page: the screen's image, then the device's name, firmware, uptime, free memory and preset"> <img src="images/web/wifi.png" width="260" alt="The Wi-Fi page: on Home as 192.168.1.57, the saved networks Home and Cottage, and networks in sight"> <img src="images/web/place.png" width="260" alt="The Location and time page: a place search, the name Brno with its latitude and longitude, and the time zone list"></p>
<p><img src="images/web/sync.png" width="260" alt="The Sync page: the last sync at 05:30 with every step ok, the solar forecast and the house's energy included, the clock chip's trim, Sync now, and the schedule with its shortcuts"> <img src="images/web/radar.png" width="260" alt="The Radar page: the weather radar's preview, its source ČHMÚ, the newest frame at 20:40, and its centre"> <img src="images/web/device.png" width="260" alt="The Device page: language, temperature unit, sensor offsets and how often to measure"></p>

The page asks for a password, chosen on the first visit from a phone on the device's own network. After five wrong passwords it waits a minute. Wi-Fi passwords and the web password are never shown again or included in backups. On your network the page answers only to its own name or address. If you forget the password, reset it in the menu: Wi-Fi ▸ Reset web password.

## Syncing

A sync turns Wi-Fi on, sets the clock, fetches the forecast, the air quality, a radar frame, the solar forecast and the house's reading, then turns Wi-Fi off again. The radio is on for at most 45 seconds; a typical sync takes 3 to 4. A failed sync is tried again after 15, 30 and 60 minutes, except on a low battery. The house's reading failing alone fails no sync.

| Mode | When |
|---|---|
| At set times | At up to 8 times a day; 05:30 by default |
| Every interval | Every 15 minutes to 24 hours |
| Always on | Wi-Fi stays on: the weather every hour, the radar every 5 minutes, the flight radar, and the web page on your network. Meant for USB power |
| Only when asked | From the menu, the web page or the console |

**One step on its own.** On the Sync page each step's row, Wi-Fi aside, has **Run now**: it runs that step alone in a few seconds, say MQTT after you change the Home Assistant automation, or Weather after a new place. Its row then shows that run's result and time. A run alone isn't a sync: the last sync, its retries and the next one stay as they were. A step that is switched off, or has nothing to run (no solar source, PC stats or MQTT off), has its button greyed out, with the reason beside it. **Sync now** still runs every step. On the console: `sync now mqtt`.

Quiet hours stop syncs from starting at night; a sync due then runs as they end. In Always on, Wi-Fi goes off for them. BOOT double on the dashboard switches Always on on and back to the mode before.

Each step but the time can be switched off, on the Sync page or in the menu's Sync ▸ Steps: a step that is off makes no requests, and its data age out as usual. The time always runs, as the clock and its trim need it. The solar forecast and the house's energy also need their source set on the Solar page.

<p><img src="images/web/sync-steps.png" width="260" alt="The Steps card on the Sync page: weather, air quality, radar, solar forecast and house energy, each with a checkbox, and Save steps"></p>

Info in the menu shows the last sync's time and the first step that failed. The Sync page shows every step.

## Time

The PCF85063 clock chip keeps the time through sleep and runs the device's wake-ups. Each sync sets it from NTP to the millisecond, and measures how far it drifted since the last one. This board's crystal runs about 3.4 s a day slow, so the device trims the chip once two syncs are at least 20 hours apart.

The board has no backup cell for the clock yet: switched off with PWR, it loses the time. At the next start it syncs at once if Wi-Fi is set up; otherwise the status bar says "Set time". The web page sets the clock from the phone when it finds it lost.

Time zones come from the full IANA list on the web page, or a short list in the menu. Daylight saving follows the zone's rules.

## Battery and power

The level comes from the cell's voltage through a Li-ion curve. On the Device page you can enter your own full and empty voltages, or let the device learn this cell's curve from one full discharge, about a week. Charging is worked out from the voltage rising, as the board has no charge signal.

- Below 15 % the status bar marks the battery and failed syncs aren't retried.
- At 3.3 V the "Battery empty" screen stays until the cell is charged. Only KEY wakes the device then.

<p><img src="images/panel/critical.png" width="400" alt="The Battery empty screen: an empty battery, Please charge me, and the time it was drawn"></p>

The device sleeps between wake-ups: light sleep by default, with about 60 ms awake per minute. A daily sync costs about 0.1 mAh. The stock board's 3.3 V converter is stuck in its forced-PWM mode, though, and draws about 60 mW whatever the firmware does. That sets battery life at roughly 9 days on a 3400 mAh cell, an estimate from the measured floor. A board rework, the converter's PS/SYNC pin tied to ground, would enable its power-save mode. Measurements are in [power.md](power.md).

## Languages

The device speaks English, Czech and Polish: the menu, the fields, weekdays, months and number formats. Pick one in the menu (System ▸ Language) or on the Device page. Czech and Polish also bring their countries' public holidays. Name days wait for a source whose licence allows redistribution. The web page is in English. The Polish pack came from a contributor, reaper7.

<p><img src="images/panel/home-cs.png" width="400" alt="Classic in Czech: Pátek 25. září, 23,4 °C, 45 %, Úplněk, 87 %"></p>

## Updates, backup and reset

- **Firmware updates** go through the Firmware page: upload `reflbo.bin` from a build. The device checks the image, writes it beside the running one and restarts into it. If the new firmware doesn't run properly for its first minute, the device goes back to the previous one.
- **Backup** downloads the settings and presets as one JSON file, without passwords or keys. Restore checks every file before it replaces anything. A second Forecast.Solar plane waits for its key, which a backup doesn't carry: the forecast uses the first plane until you set one.
- **Factory reset**, in the menu or on the Backup page, erases the settings, presets, saved networks and the web password, then restarts with the first-run screen.

## For developers

Everything that draws can be checked without looking at the device. The firmware renders on the host for tests, and over USB the console takes screenshots, injects values and presses buttons:

```sh
tools/idf.sh exec python tools/screenshot.py -o captures/screen.png
tools/idf.sh exec python tools/devlog.py --cmd "field set env.temp -5.5" --cmd "btn key short"
```

[AGENTS.md](../AGENTS.md) has the build, the console commands and the hardware notes. The [design spec](specs/2026-09-25-firmware-design.md) has every decision, and the [plans](plans/) show how each milestone was built. `python3 tools/docs_images.py` makes the panel images in this guide from the golden renders.

## Coming next

- **Audio (M9, planned).** Alarms that ring from sleep, with snooze; internet radio.
- **microSD (M10, planned).** Agreed: the charts' history kept on the card when one is in, as a setting. Other uses to be agreed, such as longer histories and graphs, sounds and station lists, or a detailed map.

The roadmap is in [AGENTS.md](../AGENTS.md#2-status-and-roadmap).
