# ESP32 Flight Radar - 7 Inch

A real-time Flight Radar built using the **Elecrow 7-inch CrowPanel Advance HMI Display**. The project downloads live aircraft data from the **OpenSky Network API** and displays nearby aircraft on an animated radar with a touchscreen interface.

Support our open source projects:

[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-29ABE0?logo=kofi&logoColor=white)](https://ko-fi.com/techtalkies)

Video tutorial:

[![Youtube Video](https://img.youtube.com/vi/_Vu7CyQgKxw/0.jpg)](https://www.youtube.com/watch?v=_Vu7CyQgKxw)

## Features

- ✈️ Live aircraft tracking using the OpenSky Network API
- 📡 Animated radar sweep
- 🎯 Aircraft position prediction between API updates
- 📱 7-inch capacitive touchscreen interface
- 🛩️ Previous/Next aircraft selection
- ⭐ Selected aircraft highlighting
- 🏷️ Optional aircraft labels
- 🌍 Configurable radar center coordinates and range
- 🗺️ Route, airline and flight status when the merge service has them
- ⬆️ Climb and descent rate in feet per minute
- 🧒 Rotating "fun fact" comparisons for younger plane spotters
- 📶 WiFi captive portal setup
- 🔑 Secure API credential storage
- 💾 Settings saved in NVS
- ⚡ Built with ESP-IDF and LVGL

---

## Hardware

- Elecrow CrowPanel Advance 7" ESP32-S3 HMI Display **V1.2**
- 3D printed case

---

## Software

- ESP-IDF
- LVGL 8
- SquareLine Studio
- FreeRTOS
- OpenSky Network REST API

---

## Setup

1. Go to the [Tech Talkies Flasher](https://techtalkies.github.io/flash.html) page.
2. Select the Flight Radar V2
3. Flash and enjoy!

---
## WiFi Configuration

WiFi setup is performed directly on the touchscreen. On the WiFi configuration page,

1. Select your WiFi network.
2. Enter the password using the on-screen keyboard.
3. Save the settings.

The device will automatically connect to the configured network on future boots.

---

## OpenSky API Configuration

An OpenSky Network account is required for live aircraft data. Create one and download the API credentials: https://opensky-network.org/

After connecting the device to WiFi:

1. Note the IP address displayed in the status bar.
2. Open that IP address in a web browser on the same network.
3. Browse the downloaded API credentials file.
4. Upload the credentials.

The credentials are securely stored in NVS and only need to be configured once. Reboot to start the radar.

---

## Radar Settings

The following settings can be configured directly on the touchscreen:

- Latitude and longitude
- Range (5–200 km)
- Poll interval
- Auto-cycle interval

The screen loads the current values every time it opens, and any field left
unchanged or blank keeps its saved value. **West longitudes are negative**; use
the numeric keyboard's `+/-` key for the minus sign.

These settings are automatically saved and restored after reboot.

The same settings, plus the fun-fact rotation interval, can be set from the
browser config page described below, which is easier than the touchscreen
keypad.

---

## Web Configuration Page

With the device on Wi-Fi, open `http://<device-ip>/` from a browser on the same
network. The page supports:

- Uploading the OpenSky `credentials.json` file.
- Setting or clearing the merge-service **data source URL**.
- Setting the radar **latitude, longitude, sweep range (5-200 km)**,
  **auto-cycle** (`0` = manual, `2`–`120` s) and **fun-fact rotation**
  (`3`–`120` s, default 18 s).
- A status line showing the aircraft count, poll interval, fact interval,
  internal free heap and the active data source.

There is no authentication on this page, so only run it on a trusted network.

---

## Screens

- Live Radar
- Aircraft Information
- WiFi Setup
- OpenSky API Configuration
- Radar Settings

### Reading the screen

The **left panel** is now the "fun" side:

- **FUN FACT** — a large, rotating comparison such as "About 5 Empire State
  Buildings high!", "2 times faster than a cheetah!" or "Only 9 km from you!".
  It changes every 18 seconds by default and is adjustable (3–120 s).
- **SELECTED PLANE** — callsign and type, airline (or flight status/category),
  distance and compass bearing from the radar centre, and how old the data is.
- **SKY RIGHT NOW** — how many aircraft are inside the circle, the closest one
  in km, and the highest one in feet.

The **right panel** keeps the per-aircraft numbers:

- **Name** — callsign (or registration/ICAO hex when there is no callsign).
- **Altitude** — feet above sea level.
- **Speed** — km/h plus a compass direction.
- **Route / Airline / Origin** — origin and destination city names when the
  merge service supplied them, otherwise the airline, otherwise the country.
- **Status / Category** — flight status, or the aircraft category when no
  status is available.
- **Climb / Descending** — vertical speed in ft/min, or "Level".
- **Type** — friendly aircraft type and ICAO code at the bottom of the panel,
  e.g. `Airbus A320 (A320)` or `helicopter (B407)`.

The web setup page also has an **auto-cycle** setting: `0` keeps the selected
aircraft until you press the on-screen arrows, while `2`–`120` rotates through
the aircraft automatically.

---

## Roadmap

- [ ] Touch aircraft selection
- [ ] Aircraft trails
- [ ] Aircraft icons by category
- [ ] Day/Night themes
- [ ] Adjustable radar range
- [ ] Airport database
- [ ] Aircraft search
- [ ] Distance rings
- [ ] ADS-B receiver support
- [ ] Offline mode

---

## License

MIT License

---

If you build one, I'd love to see it! Feel free to open an issue or submit a pull request with improvements.
