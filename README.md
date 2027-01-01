# SenseCAP Indicator firmware

ESPHome firmware for the Seeed SenseCAP Indicator D1, an ESP32-S3 device with a 4-inch, 480 × 480 touchscreen. The Windows flasher installs and switches between firmware builds. Most screens are drawn pixel by pixel.

![Seven of the media firmwares](docs/media-preview.png)

## Firmware catalog

| Group | Examples |
| --- | --- |
| Live data | Plane Spotter, Harbor, Downeaster, MBTA, ISS, Cupola, Radar, Lightning, Quakes, Seismograph, and Deep Space Network. Buoys, Tides, Summit, Airfield, Moosehead, Ice Out, Fire Lookout, and Volcano turn readings into scenes. |
| Scenes | Diorama has 32 scenes that run on their own. Other builds include Painter, Outpost, River Delta, and Elevators. |
| Pets | Aquarium, Hatchling, Hermit Crab, Dragon, and Roommate grow over real days and keep their state across restarts. |
| Media | Chess from Lichess TV, Go TV, Spotify Now Playing, Pool Hall, Ballpark Replay, and Marble League. |
| Dashboards | Desk, Ticker, Engine Room for PC stats, and Perch for coding agents. Perch has its own repository. |
| Stories | Adventure follows four characters through a dungeon over real days. |

The [full catalog](docs/firmwares.md) lists what each build shows and whether it needs a PC. Local data is set up for Portland, Maine. Change the location constants at the top of the relevant companion module to use a different place.

## Install and switch firmware

Install `uv` and use Python 3.12 or later. Put `wifi_ssid`, `wifi_password`, `api_key`, and `ota_password` in your local `firmware/secrets.yaml`. [Install uv](https://docs.astral.sh/uv/)

From the repository root, open the flasher.

```powershell
uv tool install esphome
cd companion
uv run python -m sensecap.flasher
```

Choose a firmware and click **Install**. The flasher rebuilds it if its source has changed, uploads over Wi-Fi, and falls back to USB if needed. The first build takes about ten minutes.

Each entry includes its controls and requirements. Firmware you haven't tried is listed first. **NEW** marks firmware you have never installed, and **UPDATED** means its source changed since your last install. Once you install one or click **Mark as tried**, it moves to its own section. The flasher also has search, favorites, and a brightness control. Adjust brightness manually because the screen has no automatic dimming.

To check the device or install from the terminal, run these from `companion/`.

```powershell
uv run python -m sensecap.flasher --list
uv run python -m sensecap.flasher --install desk
```

## Windows companion

Firmware that needs external data uses a module in `companion/sensecap/<name>.py`. The `sensecap.service` process runs the module that matches the device's active firmware. Enable **Run the screen's PC side at login** in the flasher to start it with Windows. Scenes, Stories, and most Pets run on the device without a companion.

- Harbor and Lighthouse need an [AISStream](https://aisstream.io) key.
- Now Playing needs a Spotify app. From `companion/`, run `uv run python -m sensecap.nowplaying --login`.
- Desk and Ticker are examples wired to the original installation's home services.

## Build one firmware

The build script calls ESPHome from your PATH. Run it from the repository root with the desired YAML filename.

```powershell
pwsh -File firmware/build.ps1 desk.yaml
```

Firmware YAML and headers live in `firmware/`. `pixels.h` contains shared drawing code, and the `dio_*.h` files define Diorama scenes. The flasher reads `flasher/catalog.json` for its list and `flasher/guides.json` for the instructions shown on each entry.

[MPL-2.0](LICENSE). See the [data and map credits](docs/credits.md).
