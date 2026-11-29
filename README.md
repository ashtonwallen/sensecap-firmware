# sensecap-firmware

Firmwares for the Seeed SenseCAP Indicator D1 (4" 480x480 touch screen, ESP32-S3), plus a Windows flasher that switches between them. Built with ESPHome. Most of them draw their screens pixel by pixel.

![Seven of the Media firmwares](docs/media-preview.png)

## Firmwares

Full list with descriptions: [docs/firmwares.md](docs/firmwares.md).

| Group | What's in it |
|---|---|
| **Live** | Real data drawn on screen: Plane Spotter, Harbor, Downeaster, MBTA, ISS, Cupola, Radar, Lightning, Quakes, Seismograph, Deep Space Network. Scenes from live readings: Buoys, Tides, Summit, Airfield, Moosehead, Ice Out, Fire Lookout, Volcano. |
| **Scenes** | Diorama (28 self-running worlds), Painter, Outpost (sci-fi station consoles), River Delta and Elevators. |
| **Pets** | Aquarium, Hatchling, Hermit Crab, Dragon, Roommate and more. They grow over real days and remember their state across restarts. |
| **Media** | Chess (Lichess TV), Go TV, Now Playing (Spotify), Pool Hall, Ballpark Replay, Marble League. |
| **Dashboards** | Desk, Ticker, Engine Room (PC stats), Perch (coding agents as birds, own repo). |
| **Stories** | Adventure, in which four adventurers explore a dungeon over real days. |

Local firmwares are set up for Portland, Maine. Locations are constants at the top of each companion.

## Flasher

```powershell
cd companion
uv run python -m sensecap.flasher
```

Pick a firmware and click Install. The flasher rebuilds it if the source changed and uploads it over Wi-Fi, or over USB if Wi-Fi fails. The first build takes about 10 minutes.

- Each firmware's page shows how to use it: touch, views, what it needs.
- NEW marks ones never installed. UPDATED marks ones reworked since.
- The flasher has favorites, search and a brightness slider. The screen doesn't dim on its own.
- `--list` shows what's running. `--install desk` installs without the window.

## PC side

Firmwares that need outside data have a companion in `companion/sensecap/<name>.py`. `sensecap.service` runs whichever one matches the firmware on the screen, with no window. Tick "Run the screen's PC side at login" in the flasher to start it with Windows. Scenes, Stories and most Pets need nothing from the PC.

## Setup

- [uv](https://docs.astral.sh/uv/) and Python 3.12+. ESPHome comes in through `uv`.
- `firmware/secrets.yaml` (not in git): `wifi_ssid`, `wifi_password`, `api_key`, `ota_password`.
- Harbor and Lighthouse need a free [aisstream.io](https://aisstream.io) key. Now Playing needs a Spotify app: `uv run python -m sensecap.nowplaying --login`.
- Desk and Ticker read from my own home services. Treat them as examples.
- Build one firmware at a time: `firmware/build.ps1 <name>.yaml`.

## Layout

- `firmware/`: one `.yaml` and `.h` per firmware. `pixels.h` is the shared drawing base. `dio_*.h` are Diorama scenes.
- `companion/`: PC side and flasher.
- `flasher/`: `catalog.json` (what the flasher lists), `guides.json` (how to use each).
- `docs/`: [firmwares](docs/firmwares.md), [credits](docs/credits.md), backlog, flash log.

## License

MPL-2.0. Data and map credits in [docs/credits.md](docs/credits.md).
