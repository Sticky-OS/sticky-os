# Optional apps

Apps a board doesn't carry in its firmware: their owner installs them from the setup app's
*Optional apps*, and they're kept on the board (or its microSD card when the board is full). A
board opens only packages signed by the store key, and the key signs only after a person reviewed
and tested the app on a board.

```
apps/<id>/            an app's source
  app.json            id, name, version, api, description, author, category, tags, regions...
  *.c, *.cpp          code, against sdk/sticky_app.h only (no firmware symbols)
  icon.png            64 x 64, black on white (optional: the board draws the name's initial)
  data/               files the app reads
  test/run.sh         its own tests on a computer (optional; CI and the release run it)
apps/sdk/             build.sh, sticky_app.h (the API table), minilibc.c
apps/tools/           sign.py (the release job's), publish.py (the .sapp and the store's catalog)
apps/dist/<id>/       build output, not in git: app.elf, data/, icon.bin, manifest.json (+ .sig)
```

## Changing an app

1. A pull request changes `apps/<id>/` and raises `version` in `app.json`. CI builds every app
   (`apps/sdk/build.sh`, unsigned) and runs the apps' tests.
2. A maintainer reviews the source and **tests the build on a board**. Not possible yet: a board
   opens only packages signed with the store key, and there is no developer mode that trusts a
   maintainer's own test key. Until there is, the test happens on a board flashed with a test build
   whose store key is a test key.
3. Merge, then tag the merged commit `app/<id>/v<version>` (e.g. `app/clujbus/v1.0.2`).
4. **App release** (`.github/workflows/app-release.yml`) builds it again from the tag, waits on the
   `store-signing` environment's reviewer, signs it, and opens a pull request adding
   `site/src/apps/<id>-<version>.sapp` and the catalog entry.
5. Merging that pull request publishes it. Boards see *Update* in Optional apps; nothing installs by
   itself.

Firmware and apps are released apart: a new timetable for ClujBus is a new ClujBus version, not a
Sticky OS release. An app needing a newer app interface (`api` above the firmware's) shows
"needs a newer Sticky OS" and won't install.

## On this computer

```
apps/sdk/build.sh apps/clujbus                      # apps/dist/clujbus (the ESP32 compiler of the Arduino core)
apps/clujbus/test/run.sh                            # its tests
STICKY_STORE_KEY=~/keys/store.pem apps/tools/sign.py apps/dist/clujbus   # a test key, never in this repo
apps/tools/publish.py site/src/apps clujbus         # the .sapp and catalog.json for the setup app
```

The build is reproducible: the same source gives the same `app.elf` and manifest, so a release
can be checked against the source by building it again.

## Trying a build on a board

```
apps/tools/install.py apps/dist/sysmon               # over USB, as the setup app installs one
```

The board opens only what the store key signed, so this needs a test build of the firmware
whose `STORE_KEY` (`firmware/sticky-os/sdapps.ino`) is your test key's public half, and a
package signed with that key. Never commit that change.

## Messages from a computer (app interface 3)

An app can be sent text by a computer ("host" here is that computer, not a hostname): over the
cable (the setup protocol's `app_data`) or through the owner's MQTT broker (retained messages
under `sticky/app/<app id>/<channel>`, read once a minute while the app is on screen). Either way
only for an app whose `app.json` has `"needs": {"host": true}`. It reads them with `host_read`
and hears of a new one as `STICKY_EV_HOST`; see `sdk/sticky_app.h` and
[the protocol](../docs/protocol.md). Such an app parses text from anyone on the broker, so it
needs a test that feeds it hostile messages under the sanitizers. `apps/sysmon` is the first.

## Home Assistant (app interface 5)

An app whose `app.json` has `"needs": {"hass": true}` can talk to the owner's Home Assistant over
its websocket API. The firmware holds the connection (`firmware/sticky-os/hass.cpp`): it opens it
when the app opens and closes it when the app does, logs in with `hass.token` itself (the app never
sees the token), pings, and reconnects after a drop. The app sends requests with `hass_send` (the
firmware numbers nothing: the app writes its own `id`s), hears each message as `STICKY_EV_HASS`
(`a` 0, `text` the JSON) and each change of the connection as `STICKY_EV_HASS` with `a` -1
(`hass_state` says which, and why it failed). `hass_redraw` is the owner's `hass.redraw`. Messages
come from the owner's server, but the app still parses them as hostile: `apps/hass` has the tests.

On a timer wake from deep sleep with the Home Assistant app on screen, the firmware reconnects,
waits until the app has had its messages and Home Assistant has gone quiet (30 s at most), draws
once and sleeps again (`refresh.*` sets when).

## ClujBus

It was built into the firmware until it became the first optional app: now it's on a board's Home
only once installed from Optional apps. On a board that had the built-in one, installing it brings
the old favourites along (`firmware/sticky-os/clujbus_legacy.ino`). Its timetables are made by
`apps/clujbus/tools/gen_data.py <timetables.json>`: run it when CTP's data is renewed, raise the
version, and release.
