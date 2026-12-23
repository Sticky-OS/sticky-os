# Home Assistant

Your Home Assistant dashboards on the Sticky: each view is a page of tiles. Only what needs looking at
(a door left open, a link down, a low battery) is drawn in black. The words are Home Assistant's own,
in the board's language (all eleven of the board's; Home Assistant's own state words too). Tap the title (or press OK) to switch view or dashboard.

The board talks to Home Assistant directly over its websocket API, so there's nothing to install in
Home Assistant and no MQTT broker in between.

## Set up

1. **Make a user for the board in Home Assistant** (recommended): Settings, People, Add person, with
   *Allow login* on, *Administrator* off and *Can only log in from the local network* on.
2. **Make a long-lived access token**: log in as that user, open your profile, Security, *Long-lived
   access tokens*, Create token. Copy the token; Home Assistant shows it only once.
3. **On the Sticky**, in the setup app, set:
   - `hass.url`: Home Assistant's address, e.g. `http://homeassistant.local:8123` or
     `http://192.168.1.20:8123`. An `https://` address works too: with a certificate from a public CA
     (Nabu Casa, Let's Encrypt), or one signed by your own CA, set under Advanced → MQTT broker
     (`mqtt.ca`). With that set, the board tries your CA first, then the public ones. A self-signed
     certificate can go there too; it needs the IP address or name you use in its subjectAltName. One the
     board can't trust shows "Home Assistant's certificate isn't trusted".
   - `hass.token`: the token. It is write-only: the setup app never shows it again, and the app never
     sees it. The firmware logs in itself.
4. Open **Home Assistant** on the board.

The board shows every dashboard that has its own layout (Settings, Dashboards), the default one
included once you have *taken control* of it. An auto-generated dashboard has no layout to show, because
Home Assistant's browser front end makes it up. At most 8 views are shown, across all dashboards.

## What a token can do

Home Assistant tokens can't be limited to reading. The user the token belongs to can control the
devices its role allows. That's why a separate, non-admin, local-only user is recommended. This app only
reads: it asks for the dashboards' layout (`lovelace/config`), the states of what they show
(`subscribe_entities`, only those entities) and the words for those states
(`frontend/get_translations`).

## What's drawn

Tiles, entities, glance, buttons, sensors, thermostats (the temperature now), lights (brightness),
covers (position), locks, alarm panels, weather, gauges (with a bar), headings, sections and plain
markdown, with conditional cards and visibility rules honoured. Anything else (maps, graphs, history,
pictures, templates) is counted in "N cards not shown".

A state that is a moment (a timestamp sensor, when a button was last pressed or a scene last activated) is
said as Home Assistant's dashboards say it: "9 minutes ago", "In 3 hours", in the board's language, and
kept right as the minutes pass. A row's own `format` (`date`, `time`, `total`...) isn't followed.

## Tests

- `test/run.sh`: the app with a stand-in firmware and a stand-in Home Assistant, plus `ha.c` against
  what a real Home Assistant sent (`test/fixtures`), under the sanitizers.
- `test/cards.py` (run by `run.sh`): a dashboard with every common card type, captured from a real
  Home Assistant (`fixtures/cards_*.json`), and what each card must become on the board.
- `firmware/test/hass/run.sh`: the websocket client's frames, handshake and address parsing.
