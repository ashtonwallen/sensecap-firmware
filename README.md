# SenseCAP

Firmwares and a flasher for the Seeed SenseCAP Indicator D1 (4" 480x480 touch screen, ESP32-S3). Built with ESPHome and LVGL.

## Firmwares

| | |
|---|---|
| **Perch** | Claude Code and Codex sessions as birds on a wire. Lives in `D:\Projects\Simulations\Perch`. |
| **Desk** | Read-only pages, swipe to change: Main (clock, weather, next event, tasks, upkeep due today, Focus timer, door camera), Services, Week, Agents, Markets. |
| **Ticker** | Headlines one at a time, crawl along the bottom. Situation Room when running, dashboard feeds otherwise. Tap for next. |
| **Diorama** | Thirteen self-running scenes (ants, tide pool, beehive, starlings, sheepdog, traffic, penguins, intersection, spider, leafcutters, sandpile...). Swipe up for a clock. |
| **Aquarium** | Guppies with real genes. Court, breed, die; lineages run for generations. |
| **Ecosystem** | Sealed jar of shrimp, snails, algae and plants, balanced by daylight. |
| **Hatchling** | Pixel pet. Hatches, grows over real days, runs away if ignored. |
| **Village** | Harbour village on real hours and real Portland weather. Feuds, festivals, weddings. |
| **Lighthouse** | Keeper on a Maine point. Real sky, real ships in Casco Bay from AIS. |
| **Feeder** | Backyard feeder. Birds really seen near Portland this month. |

## Flasher

```powershell
cd D:\Projects\SenseCAP\companion
uv run python -m sensecap.flasher
```

Pick a firmware, click Install. Builds if the source changed, uploads over Wi-Fi (USB as fallback). First build takes about 10 minutes.

`--list` prints where the screen is and what's running. `--install desk` installs without the window.

## PC side

Desk, Ticker, Perch, Village, Lighthouse and Feeder need the PC: dashboard data, headlines, agent events, weather, ships, bird counts. `sensecap.service` runs whichever one matches the firmware on the screen, with no window. Tick "Run the screen's PC side at login" in the flasher to start it with Windows (a shortcut in the Startup folder). Diorama, Aquarium, Ecosystem and Hatchling need nothing.

Agent events come from Halo's Claude hooks (`claude_forward_extra_ports: [47616]` in `halo.yaml`) and Perch's Codex hook.

## Setup

- `firmware/secrets.yaml` (not in git): `wifi_ssid`, `wifi_password`, `api_key`, `ota_password`, optional `homebase_token`. Same values as Perch's, so every firmware accepts the same updates.
- Dashboard data uses the Personal Dashboard agent key from Claude Code's MCP setting, read at run time.
- Door camera: homebase needs Blink connected and a client key in `homebase_token`. Until then the button says what's missing.
- Lighthouse reads the AIS key from Situation Room's config at run time.
- The camera relay listens on port 47617. Windows asks once whether to allow it on private networks.
