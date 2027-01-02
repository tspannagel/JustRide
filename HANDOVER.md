# Handover: KICKR Head Unit

Planning was done in a Claude chat on 26 Oct 2026. Firmware for M0–M3b and M6 (strategy A) was written the same day, **without a compiler or hardware**. Read `CLAUDE.md` first; `docs/plan.html` has the full plan with diagrams.

## Status

- Planning: done (hardware choice, protocols, architecture, data formats, stats app, milestones).
- Hardware: the user's board is a **V4.0** (REV 4), not V3 (2026-10-28). `bsp.c` was ported to V4 from Waveshare's V4 BSP: CH32V003 helper at 0x24 instead of TCA9554 + SW6106, SD over 1-bit SDMMC, Waveshare's ST7701 init table and 16 MHz timing. First boot on the board: CH32, RTC (0x51) and GT911 (0x14) respond, the device reaches `jr>`, BLE scans. LVGL's built-in 64 KB pool overflowed while building the screens (hang); now `CONFIG_LV_USE_CLIB_MALLOC`. Later the same day: picture correct after switching to one frame buffer + LVGL partial rendering (direct mode on two buffers ghosted); touch works after driving GT911 INT (CH32 EXIO2) low through reset; SD mounts after enabling internal pull-ups (~1.5 MB/s write, ~1 MB/s read). After `idf.py flash` with a card inserted the USB console sometimes stays silent until the board is re-plugged. Open: backlight PWM polarity, the 0x5e seen in post-boot scans (likely a scan/touch-poll clash).
- Firmware: everything is written, including Zwift Ride support (unverified button table) and multiple riders (2026-10-27). **The firmware compiles and links with ESP-IDF 5.3.2 in CI and on the user's Mac** (`.github/workflows/ci.yml`; 1.6 MB image, 73 % of the app partition free). Display, touch, SD, the Zwift Ride and the KICKR connection run on the user's V4 board (see Hardware); ride behaviour on the trainer is still to be checked. `dependencies.lock` is committed (pins component versions).
- Verified off-device: pure components (proto_ftms incl. the control-point state machine, workout/zwo, metrics, vshift, ride, recorder CSV/FIT) pass host tests under ASan/UBSan; FIT output decodes with fitdecode; the statistics app runs in headless Chrome against CSVs from the real recorder code.
- MCP server (2026-10-31): `tools/mcp_server.py` lets Claude read stats and add workouts over the device's web API (manual 7.9). Tested against `web_dev.py` samples (mcp 1.30 and 2.3, stdio); not yet tried against the real head unit or in Claude Desktop.
- Virtual gears (2027-01-02), **not yet tried on the bike**: the user felt no difference on a route, and gear 1 seemed the heaviest. Both were real: air drag wasn't scaled (flat road: under 1 % grade across 24 gears) and negative grades were multiplied (reversed downhill). Now the full road force at the gear's speed, and speed/distance follow the gear. Distances and times of route rides before this aren't comparable (race your best). To check: feel per shift on the flat, climb, descent; resistance steady in high gears (the grade follows the speed, 2 writes/s).
- Gear settings (2027-01-02): Settings → Gears on the device (real chainring/cog, number, lightest, heaviest). Not in the web app.
- Slow connecting (2027-01-02), **not yet tried on the device**: the sensor search was held while Wi-Fi joined (≤ 15 s) and then ran only 20 s of every 80 s, so a sensor missed at power-on waited a minute. Now `components/radio`: sensors first at power-on, then Wi-Fi; 3 s of every 12 s afterwards (same share of the radio); at once after a loss. Wi-Fi: last IP requested again, access point 15 s later if only DHCP is missing. `ble_mgr` (scan and connect parameters, back-off) is unchanged. To check: time from power-on to all three sensors and to the IP (console log), web app speed with a sensor missing. Needs the Mac's old `sdkconfig` deleted (new default).
- NAS said "Head unit off" / "sync failing" while the device was on Wi-Fi (2027-01-02, **not yet confirmed on the NAS**): one timed-out request or two slow files marked it off. Now only `/api/info` decides; the bar shows the address tried and the reason. Needs a new NAS image.
- Reliability/performance review (2026-12-23), **not yet tried on the device**: SD read errors no longer delete or empty anything (recovery, listings, settings, plan sync, NAS mirror), refused trainer commands are retried, a hung control task means lowest resistance, a sensor that failed to set up is found again without a restart (the scan restarts when its 60 s pause ends; scan timing and connection parameters unchanged), fewer redraws. To check on the bike: all three sensors + watch connect, "Forget paired devices", switching riders with a strap, a full ride, `diag mem` (free internal RAM, dropped events).
- User manual: `docs/manual.html` with screenshots rendered from `main/ui.c` by `tools/ui_shots/shots.sh` (device screens) and of the stats app with generated sample rides.

## Decisions made

| Topic | Decision |
|---|---|
| Framework | ESP-IDF ≥ 5.3, C11 (confirmed 2026-10-26) |
| Riders | Up to 8 in settings.json, picked on the home screen; per rider: rides folder, FTP, max ERG, weight (W/kg only), max HR (HR zones), HR strap. FTP is only suggested after a ride (95 % of best 20 min), never applied automatically (2026-10-27). Built-in FTP ramp test (2026-10-30): weight-based steps, auto-end into cool-down, 75 % of best minute, applied at once with a "Keep old FTP" undo on the summary (first test ride: the offer was missed), `ftp_known` flag drives the prompts; fail thresholds (60 rpm / 80 % / 10 s) still to be tried on the KICKR |
| Controllers owned | Zwift Ride only → plain ZAP implemented (M4); encrypted ZAP (M5) not needed for now |
| FIT | Own ~300-line encoder instead of the Garmin SDK (validated with fitdecode) |
| Stats persistence | No OPFS (needs a secure context; plain-HTTP LAN isn't). Small CSVs per visit, ride CSV on demand |
| Stats vendor files | Generated by `tools/vendor_stats.sh` (pinned), not committed (34 MB wasm) |
| Wi-Fi credentials | In `/config/settings.json` on the SD card, not NVS (editable on a computer, no flash wear) |
| OTA authorization | Physical presence: tap "Allow firmware update" on the device, valid 5 min |
| Crash journal | The per-second CSV itself (fsync every 10 s) + `/rides/.journal` with ride metadata |
| Board | Waveshare ESP32-S3-Touch-LCD-4 **V4.0** (user's board, 2026-10-28), no soldering, no custom PCB |
| Power | Plain 5 V USB-A supply + USB-A to C cable; no fast chargers |
| Trainer protocol | Bluetooth FTMS (not Cycling Power, not ANT+) |
| Controllers | All Zwift controllers: Ride, Click v2 (plain ZAP), Play, Click v1 (encrypted ZAP); Sterzo and BLE HID later |
| Navigation | Touch + Zwift controllers; no hardware buttons |
| Workouts | `.zwo` files on microSD, ERG with FTP scaling |
| Virtual shifting | SIM grade from the road force in the virtual gear (2027-01-02, replaces plain grade scaling); ERG (strategy B) only if that doesn't feel right |
| Recording | FIT + per-second CSV + summary/bests CSV, all local |
| Web app | Served by the device from SD (no internet): statistics, workout builder + generator, training plans; DuckDB-WASM only for the SQL console |
| Wi-Fi | On at start-up and after each ride (files, stats, OTA); off while riding |
| NAS (optional, `nas/`) | Stdlib Python service in Docker: mirror + outbox, sync ~60 s via `/api/info`. Rides and riders belong to the device; while it's off, rider select/edit is queued (device limits checked, pushed in order; add/delete still need it, user 2026-11-18); queued plan/workout writes win over a device copy changed meanwhile, which is kept in `data/conflicts/`; a copy changed only on the device is taken. OTA and web-app uploads are streamed through to the device while it answers (user 2026-11-28; the device's tap still decides), 503 while it's off. Fixed device IP via DHCP reservation; LAN only. Also runs with no arguments on a computer (trainer.local, repo web app, `nas/data`); the first full sync (~3 min for 28 ride files) makes the device slow meanwhile. Defaults chosen by Claude 2026-11-07, user may change them |
| Web app in the firmware (2026-11-18, user's idea) | The firmware carries the web app + manual (1.2 MB gz, DuckDB stays on SD: 7.5 MB); the first start of a new build installs it on the SD card (7 s, verified on the device; ~3.6 MB PSRAM free after, rodata copy). A flash or OTA is one step; `web_deploy.sh` is only for DuckDB or web changes between firmware builds |
| Wi-Fi join (2026-11-18) | The user's home Wi-Fi ("DarkNet", FRITZ! mesh, WPA3, two nodes on channel 1) reaches the trainer at -75…-80 dBm. BLE discovery is held while Wi-Fi joins (≤ 15 s), the fallback access point is added next to the station and dropped once the home Wi-Fi gives an IP. Verified: 6/6 off/on cycles got an IP, `/api/info` 0.3–1.6 s. DHCP still takes 5–25 s at that signal; a mesh node near the trainer would fix it |
| Out of scope | 3D world, multiplayer, ANT+ |
| LVGL memory | Own allocator in PSRAM (`main/lv_mem_psram.c`), 2026-11-07: with the system malloc LVGL used ~88 KB internal RAM, DMA memory fell to 2.4 KB at boot and SD reads failed until a reboot (rides list empty, "Could not load this route", uploads "SD not writable"). Now ~97 KB DMA free; the screen still has to be checked for drift/flicker on the device |
| Visual design | "Instrument" for device and web app (2026-11-07): black ground, solid grey surfaces without borders, colour only for data (metric labels, zones, status), the primary action white with black text (black on light), no gradients or glass. Device greys are multiples of 8 (neutral in RGB565). Home: rider, clock, connection icons + Wi-Fi signal icon, next plan session, this week's rides (summary.csv), three tiles |
| Case | User designs their own from Waveshare's official STEP model (wiki → Resources → "3D STP") |

## Open questions (ask the user)

2. ~~Record alone, or also re-broadcast?~~ Answered 2026-10-30: re-broadcast as a Cycling Power + CSC sensor (`ble_srv`), so an Apple Watch records the ride. Unverified on a real watch.
3. Is it OK that the web app reloads summary/bests on every visit (no OPFS)? Fine up to hundreds of rides.

## Must verify on real hardware (don't assume)

- `pattern 0` bars in the right order and colours (picture itself looks right).
- Backlight PWM polarity (`diag bl 0` / `bl 255`); then dim/off via `bsp_backlight_pwm()`.
- USB console silent after flashing with a card inserted (re-plug fixes it): find out why.
- Touch: taps land on the right tiles (user: "taps seem to work"); corners not checked for swap/mirror.
- Zwift Ride: connects (service 0xFC82, MTU exchange first), handshake ok, button table fixed from a capture (2026-10-29). Still to try: shifting and long presses during a ride, whether a keep-alive is needed on long rides.
- KICKR Core: connects over FTMS (0x2AD2/0x2AD9 etc. found, MTU 75). Data and ERG/SIM response not checked yet.
- One frame buffer + partial rendering stays stable with Wi-Fi on (RGB drift?).
- FTMS Target Resistance (0x04) accepted by the KICKR Core; otherwise the flat-SIM fallback kicks in (log says "rejected").
- Re-broadcast (`ble_srv`): Apple Watch (watchOS 10+) finds "JustRide" under Health devices, pairs without bonding, and shows power + cadence in Indoor Cycle; scanning for sensors keeps working while advertising. Delete the Mac's old `sdkconfig` first (peripheral role was off).

## Milestones

| # | Milestone | Done when |
|---|---|---|
| M0 | Bench setup | ESP-IDF project builds and flashes; I2C scan, panel test pattern, SD mount work; nRF Connect captures of KICKR and each controller saved to `tools/captures/` |
| M1 | FTMS read + display | Live power, cadence, speed on screen; auto-reconnect |
| M2 | ERG workouts | A `.zwo` from SD runs end to end with FTP scaling and beeps |
| M3 | Recording + file manager | FIT opens in intervals.icu / Golden Cheetah; CSVs match schema; Wi-Fi upload/download work |
| M3b | Web app | Stats, workout builder/generator and plans on the device's site (done 2026-10-29, sample data; user to try on real rides) |
| M4 | Ride + Click v2 | All buttons produce InputEvts; menus navigable without touch |
| M5 | Play + Click v1 | Encrypted handshake reliable over 50 reconnects |
| M6 | Virtual shifting | Strategy A feels right across 24 gears; gear shown on screen |
| M7 | Case + mount | User's printed case, bar or stand mount |
| M8 | Extras | HR, Sterzo, HID, fan via smart plug, intervals.icu upload, OTA |

## Next steps

1. Finish M0 on the V4 board: `pattern 0`, `bl`. (Home Wi-Fi and web app work since 2026-10-29.)
2. First ride with the KICKR: connection, ERG/SIM response, file output in intervals.icu (M1–M3).
3. Zwift Ride: `zap dump on`, press each button once in a known order, save the log as fixtures in `test/host/fixtures/`, fix the bit table, add fixture tests (M4).

## After the first test ride (2026-10-30, not yet ridden)

Fixed: cadence/HR flickering "-" (unsigned wrap in the freshness check), ramp-test FTP now applied with "Keep old FTP", a failed BLE scan start is retried (HR strap stayed away until reboot; cause not confirmed from a log), distance on the ride screen.
Added the same day, host-tested but not built in this session (no ESP-IDF/LVGL in the cloud container) and not ridden:
- Auto-pause (`AUTOPAUSE_*` in ride.h): < 5 rpm and < 5 km/h for 3 s; resumes at >= 30 rpm for 2 s only if it paused itself; never on stale data or in the ramp.
- Lap/interval summary for 10 s on the stats line; power zone + time in it in the power caption.
- Routes: web app GPX -> `/workouts/<name>.route` (10 m, smoothed); device `route` component; SIM grade by distance; profile on preview + ride screen; `tools/workouts/Sample climb.route` (made up).
- To verify: `idf.py build`, `tools/ui_shots/shots.sh` (new shots: ride-interval-done, ride-auto-paused, route-preview, ride-route), auto-pause thresholds on the KICKR (does its cadence drop to 0 fast enough? does the flywheel speed fall below 5 km/h?), route distance vs. KICKR speed in SIM with virtual gears.
- Race your best (routes only: in ERG the power is set, so a race would compare intensity): `recorder_find_ghost()` picks rides with the route's name that covered it, measures the 3 fastest by average speed from their CSVs (outside the app lock, at start), `ride_set_ghost`; gap = seconds the best ride needed for the same distance minus ours, frozen at the end.
- Intervals.icu/Strava upload skipped for now (user).

## Tours: start and destination on a map, ridden in stages (built 2026-12-30, not yet ridden)

User's wish: choose start and destination on a map, then ride there freely, 30 km today, 50 tomorrow, until arrived.
- Web app: Routes → Plan on the map (`tours.js`), or the "Ride it in stages" switch for a GPX. The device resumes on its own; the web app isn't needed between rides.
- No stored position: device and web app add up the rider's rides with the tour's name since its `tour=` time in `summary.csv`. "Start again" writes a new time. Deleting ride rows or renaming the tour changes the position.
- Ride screen of a tour over 30 km shows the 30 km around the rider; `ride_start_route()` takes the start distance.
- Older firmware refuses files with `tour=`/`geo=` lines ("Can't read this file"): flash before sending the web app.
- Routing: OSRM (FOSSGIS) finds where to cut a long way, Valhalla (FOSSGIS, ≤ 150 km per request) plans the ~80 km parts with elevation; Berlin–Munich (684 km) takes ~18 s. brouter.de was tried first and killed most requests (25 of 25 for one 80 km part). Heights of planned ways are smoothed over ±150 m twice (`SMOOTH_MAP_M`): the height model showed 19–25 % walls along the Brenner valley, now 13 %.
- Tested: host tests, UI shots, the web app in a browser against the real map, search and routing services. To verify: from the browser at `http://trainer.local`; resuming on the bike, also mid-climb.

## Adaptive workouts (built 2026-10-29, not yet ridden)

User's choices: HR range adjusts power; an average watt goal is held (shortfalls made up later); cadence is a cue only; set up from builder blocks, generator presets (HR zone 2, Steady average) and a device quick start (Workouts → Zone ride).
- `.zwo`: `SteadyState` with `JrHrLow/JrHrHigh`, `JrAvg="1"`, `JrCadLow/JrCadHigh`, `JrMin/JrMax` (FTP fractions). Parsed into `goal_t` (≤ 16 per workout, `segment_t.goal` 1-based). Zwift ignores the attributes.
- Controller in `ride.c` (`adapt_update`, once per recorded second, host-tested): HR above range −5 W / 20 s (−10 W if > 5 bpm above), below +5 W / 20 s (not in hold-average parts); no HR → never raises, after 60 s back towards plan; hold-average spreads the shortfall over the remaining part (≥ 60 s), capped by the HR ceiling. Always within the part's bounds (default −30 % / +15 %, ≥ 30 % FTP) and Max ERG; sent in 5 W steps. Cadence: beep after 5 s out of range, ≤ 1 per minute.
- HR zones (2026-10-31, user: % of max HR, max HR offered after rides): 5 zones as the stats page (`metrics_hr_zone`, < 60/70/80/90 %); to ride in one, Z1 = 50–60 % … Z5 = 90–100 % (`metrics_hr_zone_pct`). `JrHrLow/JrHrHigh` both ≤ 1 are fractions of max HR (`goal_t.hr_pct`); `ride.c` turns them into bpm with `ride_config_t.max_hr` (`goal_hr`), so files, plans and the quick start follow the rider's current max HR. Ride screen shows the HR zone; summary offers "Set max HR" when the ride's best 10 s HR (`max_hr_peak`, every second with HR) beats it, never applied silently. Old bpm files still work. Not done: HR-reserve/LTHR zones.
- To verify on the bike: HR step sizes feel right (KICKR response lag), the cadence beep isn't annoying, hold-average after a pause.
- Not done: interval-failure rules (lower the next repeat), learning from adjustments in the web app.

