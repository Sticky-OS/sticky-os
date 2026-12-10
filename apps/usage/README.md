# Usage

An optional app: what your computers are doing, on the board. A screen a computer (up to 8), with
CPU, memory, disk, battery, load and uptime; tap a row with a bar for its graph over the last
hour, 24 hours, 7 days or 30 days.

The board measures nothing: a small program on each computer, `sticky-usage` (`host/`), measures
once a minute and sends a text message, and the app lays it out. It needs app interface 3
(a Sticky OS after 1.14).

## On each computer

Python 3.8 or newer, macOS or Linux (Windows isn't written):

    pipx install "git+https://github.com/Sticky-OS/sticky-os#subdirectory=apps/usage/host"
    sticky-usage --broker mqtts://your-broker:8883 --user you --install

It asks for the broker's password once, keeps the options in `~/.config/sticky-usage/config.json`
(readable by you only) and starts by itself from then on: at login on macOS, at boot on Linux.
`--ca file.pem` names your own CA's certificate; `--name studio` this computer's name on the board.
`sticky-usage --status`, `--uninstall`, and `--forget` (takes this computer off the broker, so its
screen leaves the board).

The board finds the computers through its own MQTT broker settings (`mqtt.host` and the ones
beside it), which must name the same broker. No broker is built in: nothing leaves a computer
unless its owner says where to.

**Without a broker**, plug the board into the computer: `sticky-usage --install` with no
`--broker` sends over the USB cable. With a broker set, a board on USB gets both, and the cable
goes on working when the broker can't be reached.

On macOS a program started at login can't reach an address on the local network until it is
allowed to (System Settings, Privacy & Security, Local Network). Until then the log
(`~/Library/Logs/sticky-usage.log`) says `No route to host`.

## History

Each computer keeps its own: `~/.config/sticky-usage/history.bin`, one file of a fixed size
(432 KB), a sample a minute for the last 30 days, the oldest overwritten. It never grows and
never holds more than 30 days. Every message carries, for each row with a percent, the last hour
(60 points), 24 hours (96 points of 15 minutes), 7 days (84 of 2 hours) and 30 days (90 of 8
hours), as averages and peaks. The board stores nothing; a computer that was off shows a gap.

## The message

Text, at most 4096 bytes, retained under `sticky/app/usage/<name>` or sent as `app_data` with
`channel` set to the name:

    title|time|when            the computer's name | its own clock | UTC seconds (optional)
    label|value|percent        a row; percent 0..100 draws a bar, "-" none
    @h|<row>|<avg>             the row's last hour: a character a point, oldest first
    @d|<row>|<avg>|<max>       24 hours; @w 7 days; @m 30 days

A character is 0..63 in `A-Za-z0-9-_` (percent = value x 100 / 63), `.` for no data. Anything
that can send this can feed the app.

## Tests

    apps/usage/test/run.sh                      # the app, with a stand-in firmware, under the sanitizers
    python3 apps/usage/host/test_history.py     # the history file and the message made from it
