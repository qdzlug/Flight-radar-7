# Flight Radar 7 — Prototype Handoff

This is the tester-facing guide for the CrowPanel 7" flight radar. The firmware
currently on the board was built on 2026-12-17 and fixes the Wi-Fi problem that
previously let it join a network but never send any data.

## What you need

- The CrowPanel 7" board and its USB-C power supply.
- A 2.4 GHz Wi-Fi network with internet access (the board has no 5 GHz radio).
- A phone or laptop on the same network, for the setup page.

## 1. Power on

Plug in the board. It boots to the radar screen. The status bar shows the Wi-Fi
signal and the IP address once it joins.

The board is already configured for the network `Vicious`. On a different
network, use the touchscreen Wi-Fi page to pick the network and enter the
password. That is the only step that has to be done on the touchscreen.

## 2. Open the setup page

On a phone or laptop connected to the same Wi-Fi, open:

```
http://<board-ip>/
```

For example, on the current network that is `http://192.168.212.36/`.

The page shows the current status and has three controls:

- **OpenSky credentials** — only needed if you want the board to fall back to
  OpenSky directly. You can leave this alone when a merge server is configured.
- **Radar Data Source** — the URL of the merge service.
- **Radar Location** — the latitude and longitude the radar is centred on.

## 3. Set the location and range

Enter the latitude and longitude of where the radar is sitting (or the area you
want to watch), plus the sweep range in kilometres (5–200), then press
**Save Location & Range**. The radar recentres immediately and saves the values
to flash. The screen loads the current values each time it opens, and any field
you leave unchanged or blank keeps its previous value.

**West longitudes are negative.** Use the numeric keyboard's `+/-` key for the
minus sign. If a longitude is entered without its minus and matches the
previous location's magnitude within 1°, the firmware restores the sign
automatically, but the browser setup page is the safer place to change
coordinates.

Without a location the radar stays at `0,0`, which is in the Gulf of Guinea, so
it will show no aircraft. A shorter range fetches and draws fewer aircraft;
20 km around Denver typically gives a handful, while 70 km gives dozens.

## 4. Set the data source

Enter the merge-service URL and press **Save Data Source**. It must be the base
endpoint, with no query string:

```
http://docker01.virington.com:8001/states/all
```

The board appends its own bounding box. If the field is cleared the board talks
to OpenSky directly instead.

The current merge service is on the home LAN only (`docker01` resolves to
`192.168.213.78`). A tester in a different household needs either a public
tunnel to that service or direct OpenSky with credentials uploaded.

## 5. Check that it works

Within one poll interval (20 s by default):

- The **Status** block on the setup page shows a non-zero `Aircraft` count.
- Targets appear on the radar sweep.
- Tapping an aircraft (or using Previous/Next) shows its details.

The right-hand card starts with the callsign, then altitude in feet, speed and
compass direction, route (city names when the flight is known, otherwise the
airline), status and climb or descent in ft/min. The lowest card shows the
aircraft type, with the friendly name and the ICAO code, e.g.
`Airbus A320 (A320)`.

The left panel holds the larger **Fun Fact**. It changes every 18 seconds by
default and can be set to 3–120 seconds on the setup page. It compares the
aircraft to things like Mount Everest, the Empire State Building, a cheetah or
the speed of sound. Below it, **Selected Plane** shows the distance and compass
bearing from the radar centre plus the data age, and **Sky Right Now** shows
how many planes are in range, the closest and the highest.

Auto-cycle is set to `18` seconds on the board, so the selected aircraft
changes on its own every 18 s. Use the on-screen `<` and `>` buttons to move
between aircraft at any time, or set it to `0` on the setup page to stop the
automatic rotation. The same page sets the fun-fact rotation interval.

`Aircraft: 0` means the location is wrong, the data source is unreachable, or
the service has no coverage there. Check the serial log if you can.

Route data depends on the FlightAware enrichment budget on the merge service.
When it is not available the card shows the airline or the aircraft's country
instead, and the rest of the card still works.

## Troubleshooting

**The board joins Wi-Fi but the status page never loads.**
Confirm the laptop/phone is on the same network and use the IP shown on the
board's status bar. The old firmware had a RAM bug that broke all unicast
traffic; make sure this build is flashed.

**The status page loads but aircraft stays at 0.**
Set the location first. Then check that the data-source URL is reachable from a
browser on the same network:

```
http://docker01.virington.com:8001/health
```

A JSON reply with `"status":"ok"` means the service is up. If it is not
reachable, the board will fall back to OpenSky after 60 s, but only if
credentials are uploaded.

**Serial log.** Connect the CH340 USB port and open a 115200-baud terminal. The
firmware logs the IP, netmask, gateway, DNS, AP BSSID/channel/RSSI, the request
URL, the HTTP status, and free internal heap.

## Reflashing

The complete image (bootloader + partition table + app) is:

```
dist/flight-radar-7-2026-12-17.bin
```

Flash it at offset `0x0`:

```bash
esptool.py --chip esp32s3 -p /dev/ttyUSB0 write_flash 0x0 dist/flight-radar-7-2026-12-17.bin
```

Flashing the app does not erase the saved Wi-Fi, location or data source.

## Known limitations

- The setup page has no password. Anyone on the Wi-Fi can change the
  credentials, data source or location.
- The board polls every 20 s, so targets move in steps; the radar extrapolates
  between updates.
- The merge service is LAN-only at the moment.
- A public deployment exposes the service to the internet and should have
  authentication or a tunnel in front of it.
