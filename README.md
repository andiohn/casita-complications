# Casita Complications

A reskin of [wendevlin/pebble-casita-watchface](https://github.com/wendevlin/pebble-casita-watchface)
that adds **plugin-API complication slots** and optional **seconds**, and can read
**Home Assistant** sensors.

![emery](docs/emery.png) ![gabbro](docs/gabbro.png) ![basalt](docs/basalt.png)

## What it does

* **Top band** — three complication slots, one full-width slot, or off.
* **Bottom band** — the same three choices, independently.
* **Clock** — vector digits scaled to fill the whole width of the display, with
  the date underneath. Seconds are drawn in the accent colour.
* **Seconds** — off, every 5 seconds, or every 15 seconds.
* **Slots** are filled by PebbleKit JS from one of:
  * `auto` — the next of your preferred readings (`preferences/complications`),
    i.e. whatever you picked in the Pebble app's complication settings;
  * `source` — one specific plugin source (category / item / property / instance);
  * `ha` — a Home Assistant entity over the REST API;
  * `off`.
* **Theme** — dark or light, eight accent colours.

## Performance

* One `Layer`, one update proc. Nothing runs between ticks.
* Seconds off: `MINUTE_UNIT` only.
* Seconds on: a single `app_timer` armed for the next 5 s / 15 s boundary — never
  a per-second wake.
* AppMessages only write flash and redraw when a value actually changed.
* The clock is a few dozen thick lines, not a font blit per glyph, so it scales
  to any display without extra resources.
* Bitmaps are requested at the exact slot size the watch reports, so nothing is
  rescaled on the watch.

## Layout

Everything is a fraction of the display, so the same code covers 144x168
(basalt, diorite, flint), 180x180 (chalk), 200x228 (emery) and 260x260 (gabbro).

| Band mode | Height | Slots |
| --- | --- | --- |
| Three slots | 22% of the display | 3 equal columns |
| One slot | 26% of the display | 1 full-width row: ring + value + label + gauge bar |
| Off | 0 | none |

## Build it

You need the Pebble SDK (`pebble` CLI) and Python 3.10–3.13.

```sh
# macOS
brew install node libpng
# Ubuntu 24.04+
sudo apt install nodejs npm libsdl2-2.0-0 libglib2.0-0 libpixman-1-0 zlib1g libsndio7.0

pip install pebble-tool        # or: uv tool install pebble-tool
pebble sdk install latest

git clone https://github.com/YOUR-USER/casita-complications.git
cd casita-complications
pebble build                   # -> build/casita-complications.pbw
pebble install --emulator emery
```

`pebble install --cloudpebble` (after `pebble login`) sends it to a real watch
with Developer Connection turned on.

## Publish the settings page (GitHub Pages)

The settings page is `config.html` at the repo root. It has to be served over
HTTPS, so GitHub Pages is the easy way:

1. Push the repo to GitHub.
2. **Settings → Pages → Build and deployment → Source: Deploy from a branch**,
   branch `main`, folder `/ (root)`. Save.
3. Wait for the green check, then open
   `https://YOUR-USER.github.io/casita-complications/config.html` to confirm it loads.
4. Edit `src/pkjs/index.js` and replace the `CONFIG_URL` constant with that
   address, then rebuild.

Until you do step 4 the watchface still works — it just opens a placeholder
settings URL.

## Home Assistant

1. In Home Assistant: **Profile → Security → Long-lived access tokens → Create token**.
2. Open the watchface settings, paste your base URL (`https://homeassistant.local:8123`
   or your Nabu Casa URL) and the token.
3. For each slot set **Source → Home Assistant entity** and fill in the entity id,
   e.g. `sensor.living_room_temperature`. Optional: label, unit, decimals, gauge
   min/max, and a value map like `on=Open,off=Closed`.

The token is stored in the phone's `localStorage` for the watch app only; it is
never sent to the watch. Home Assistant must be reachable from the phone (same
LAN, or Nabu Casa / a reverse proxy with a valid certificate).

## Repo layout

```
config.html              settings page (GitHub Pages)
package.json             app metadata, message keys, resources
wscript                  build rules
src/c/main.c             the watchface: layout, vector clock, slots, messages
src/c/digits.h           vector digit table (generated, see tools/gen_digits.py)
src/pkjs/index.js        phone half: complications, Home Assistant, settings
resources/icon48.png     app icon
docs/                    screenshots
.github/workflows/build.yml   CI: builds the .pbw on every push
```

## Credits

* Original Casita watchface: [wendevlin](https://github.com/wendevlin/pebble-casita-watchface) (MIT).
* Complication API: [Pebble plugin guide](https://developer.repebble.com/guides/plugins/preview/)
  and the `complication-face` demo in [coredevices/pebble-apps](https://github.com/coredevices/pebble-apps).

MIT licensed — see `LICENSE`.
