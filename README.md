# sensecap-firmware

Firmwares for the Seeed SenseCAP Indicator D1 (4" 480x480 touch screen, ESP32-S3), plus a Windows flasher that switches between them. Built with ESPHome and LVGL. Most draw their own pixels.

## Firmwares

| Group | Firmwares |
|---|---|
| **Dashboards** | Desk (clock, weather, tasks, services, markets, focus timer). Ticker (headlines). Perch (coding agent sessions as birds on a wire, own repo). |
| **Live** | Plane Spotter (aircraft on a radar map, own SDR or adsb.fi). ISS (world map, next visible pass, sky view). Balloon (weather balloons from SondeHub). Harbor (AIS ships on a radar scope). Downeaster (Amtrak trains and departure board). Radar (NEXRAD loop). Lightning (GOES lightning, thunder countdown). Buoys (Gulf of Maine sea drawn from live buoy readings). Quakes (USGS quakes on a turning globe). |
| **Media** | Chess (Lichess TV). Now Playing (Spotify). |
| **Pets** | Aquarium, Ecosystem, Hatchling, Village, Lighthouse, Feeder, Hermit Crab, Dragon, Roommate. Grow over real days, remember across restarts. |
| **Scenes** | Diorama (28 self-running worlds: ant farm, tide pool, beehive, starlings, sheepdog, intersection, diner...). Painter (painting that paints itself each hour, the time hidden in it). |
| **Stories** | Adventure (four adventurers delve a dungeon over real days). |

Live firmwares are set up for Portland, Maine. Locations are constants at the top of each companion.

## Flasher

```powershell
cd companion
uv run python -m sensecap.flasher
```

Pick a firmware, click Install. Builds if the source changed, uploads over Wi-Fi, USB as fallback. First build takes about 10 minutes. Brightness slider sets the backlight. Nothing dims by itself.

`--list` shows what's running. `--install desk` installs without the window.

## PC side

Live, Media and Dashboard firmwares get data from a companion on the PC (`companion/sensecap/<name>.py`). `sensecap.service` runs whichever one matches the firmware on the screen, with no window. Tick "Run the screen's PC side at login" in the flasher to start it with Windows. Scenes, Stories and most Pets need nothing from the PC.

## Setup

- [uv](https://docs.astral.sh/uv/) and Python 3.12+. ESPHome comes in through `uv`.
- `firmware/secrets.yaml` (not in git): `wifi_ssid`, `wifi_password`, `api_key`, `ota_password`.
- Harbor and Lighthouse need a free [aisstream.io](https://aisstream.io) key. Now Playing needs a Spotify app: `uv run python -m sensecap.nowplaying --login`.
- Desk and Ticker read from my own home services. Treat them as examples.
- Build one firmware at a time: `firmware/build.ps1 <name>.yaml`.

## Layout

- `firmware/`: one `.yaml` and `.h` per firmware. `pixels.h` is the shared drawing base. `dio_*.h` are Diorama scenes.
- `companion/`: PC side and flasher.
- `flasher/catalog.json`: what the flasher lists.
- `docs/`: [credits](docs/credits.md), backlog, flash log.

## License

MPL-2.0. Data and map credits in [docs/credits.md](docs/credits.md).
