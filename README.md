# sensecap-firmware

Firmwares for the Seeed SenseCAP Indicator D1 (4" 480x480 touch screen, ESP32-S3), plus a Windows flasher that switches between them. Built with ESPHome and LVGL. Most draw their own pixels.

## Firmwares

| Group | Firmwares |
|---|---|
| **Dashboards** | Desk (clock, weather, tasks, services, markets, focus timer). Ticker (headlines). Perch (coding agent sessions as birds on a wire, own repo). Engine Room (PC stats as a ship's engine room). |
| **Live** | Plane Spotter (aircraft on a radar map, own SDR or adsb.fi). ISS (world map, next visible pass, sky view). Balloon (weather balloons from SondeHub). Harbor (AIS ships on a radar scope). Downeaster (Amtrak trains and departure board). Radar (NEXRAD loop). Lightning (GOES lightning, thunder countdown). Buoys (Gulf of Maine sea drawn from live buoy readings). Quakes (USGS quakes on a turning globe). Scanner (Uniden scanner channel, history and local transcripts). Wind (real wind as flowing particle streams). Migration (night bird migration estimated from radar). Mountains (Maine ski mountains, lifts and trails lit when open). Sharks and Whales (whale, shark, seal and turtle sightings on a sea chart). Grid (New England power grid as a living landscape). Moosehead (Mount Kineo across Moosehead Lake, drawn from live weather, wind and ice). Tides (working wharf where the water stands at the real tide). Summit (Mount Washington summit from live conditions). Airfield (airport from the fence, drawn from its live weather report). Extremes (live weather at the harshest places on Earth). Fire Lookout (fire tower view with real smoke and fires). Ice Out (five lakes through ice season). Volcano (volcanoes drawn from their reported status). Cupola (view down from the space station right now). Beach Day (Old Orchard Beach from live readings). Race Tracker (long ocean and sled-dog races live). |
| **Media** | Chess (Lichess TV), Now Playing (Spotify), Pool Hall, Ballpark Replay, Marble League, Robot Soccer, Poker Room, Endless Tetris and Go TV. |
| **Pets** | Aquarium, Ecosystem, Hatchling, Village, Lighthouse, Feeder, Hermit Crab, Dragon, Roommate. Grow over real days, remember across restarts. |
| **Scenes** | Diorama (28 self-running worlds: ant farm, tide pool, beehive, starlings, sheepdog, intersection, diner...). Painter (painting that paints itself each hour, the time hidden in it). Outpost (sci-fi instrument console for five remote stations). |
| **Stories** | Adventure (four adventurers delve a dungeon over real days). |

[Preview the seven spectator firmwares](docs/media-preview.png)

| Firmware | On the screen |
|---|---|
| Pool Hall | Two players shoot nine-ball on a walnut table. Switch to the match sheet for fouls, pots and the race to five. |
| Ballpark Replay | 86 complete Retrosheet games from 1956 to 2023, stored on the Indicator. Watch the runners, open the line score or change playback speed in the program. |
| Marble League | Six marbles run six-heat cups on freshly generated downhill courses. View the terrain, standings and finish times. |
| Robot Soccer | Three recorded RoboCup 2023 matches with actual player positions. Switch between the pitch and ball territory at 1×, 2× or 4× speed. |
| Poker Room | Four simulated regulars play fixed-limit hold’em. Follow their bets, inspect recent payouts or choose when to see the pocket cards. |
| Endless Tetris | An autonomous player works through shuffled seven-piece bags. View the queue, line clears, run records and landing outline. |
| Go TV | Live 9×9 OGS games with a liberty diagram and move record. The companion includes four recorded games for gaps in live coverage. |
| MBTA Live | Reported subway and commuter rail positions on two Boston-area maps. Swipe to switch networks and tap a train for its destination and stop. |
| Seismograph | A New England seismometer on six ten-minute drum traces. Missing samples leave gaps. |
| Rankings | What the World Reads replays the latest published week of English Wikipedia daily rankings. Swipe to Hacker News Race for front-page rank, points and comments. |
| New Websites | A sample of public certificate log entries. The companion remembers when it first sees each domain and counts suffixes over the last 24 hours. |
| Rivers | Maine river discharge and stage from seven gauges, with a 24-hour history and a map of the river channels. |
| Deep Space Network | NASA's dishes at Goldstone, Madrid and Canberra, the spacecraft connected to them and the direction of each active link. |
| Ocean Profiles | North Atlantic Argo float ascents, with measured temperature against depth for the current and preceding profiles. |
| Night Window | Portland sunlight, hourly cloud forecast and Moon altitude on one local-time scale. The marked window prefers dark, clear periods with the Moon down. |
| River Delta | Water and sediment shape a branching delta. Tap to compare today's banks with the previous day. Runs on the device. |
| Elevators | Four cars serve an office tower through morning arrivals, lunch and evening departures. Tap a shaft to see its passenger load. Runs on the device. |
| Arctic Ice | The last 30 days of Arctic sea ice maps and their daily historical median edges. |

Local displays default to Portland, Maine, and the surrounding region. MBTA Live covers Boston-area rail. The tracking and science displays also use national and global feeds.

## Flasher

```powershell
cd companion
uv run python -m sensecap.flasher
```

Pick a firmware, click Install. Builds if the source changed, uploads over Wi-Fi, USB as fallback. First build takes about 10 minutes. Brightness slider sets the backlight. Nothing dims by itself.

`--list` shows what's running. `--install desk` installs without the window.

## PC side

Firmwares that need outside data use a companion on the PC (`companion/sensecap/<name>.py`). `sensecap.service` runs whichever one matches the firmware on the screen, with no window. Tick "Run the screen's PC side at login" in the flasher to start it with Windows. Pool Hall, Ballpark Replay, Marble League, Poker Room and Endless Tetris run entirely on the Indicator, as do Scenes, Stories and most Pets.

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
