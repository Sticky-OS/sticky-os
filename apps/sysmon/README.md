# System Monitor

An optional app: what your computers are doing, on the board. A screen for each computer (up to
8), with CPU, GPU, memory, disk, battery, temperature, load and uptime; tap a row with a bar for its graph over the
last hour, 24 hours, 7 days or 30 days.

The board measures nothing: a small program on each computer, `sticky-monitor` (`host/`), measures
once a minute and sends a text message, and the app lays it out.

## On the board

Sticky OS with app interface 3 (the release after 1.14). In the setup app: Apps, Get more apps,
System Monitor, Install. To use a broker, fill in Advanced, MQTT broker (host, port, user,
password, and the CA certificate if the broker has your own). Without a broker the USB cable is
enough.

## On each computer

Python 3.8 or newer, macOS or Linux (Windows isn't written). With [pipx](https://pipx.pypa.io)
(`brew install pipx`, `apt install pipx`) and git:

    pipx install "git+https://github.com/Sticky-OS/sticky-os#subdirectory=apps/sysmon/host"
    sticky-monitor --broker mqtts://your-broker:8883 --user you --install

`--install` asks for the broker's password once, keeps the options in
`~/.config/sticky-monitor/config.json` (the password too; readable by you only) and starts the
program by itself from then on: at login on macOS, at boot on Linux (systemd; at login if lingering
can't be turned on).

| Option | Does |
|---|---|
| `--ca file.pem` | Your own CA's certificate, for a broker that has one |
| `--name studio` | This computer's name in the topic (a-z, 0-9, `_`, `-`; default: its host name) |
| `--once` | Measure, send once and say what happened: the first thing to try when nothing shows |
| `--print` | Only print the message |
| `--status` | Whether it starts by itself |
| `--uninstall` | Stop it starting by itself |
| `--forget` | Take this computer off the broker and off a board on the cable: its screen leaves the board within a minute |

The board must name the same broker in its own settings. No broker is built in: nothing leaves a
computer unless its owner says where to. On the broker, the computer needs to write
`sticky/app/sysmon/<name>` and the board to read `sticky/app/sysmon/+`. For Mosquitto's ACL file:

    user laptop
    topic write sticky/app/sysmon/#
    user board
    topic read sticky/app/sysmon/#

**Without a broker**, plug the board into the computer: `sticky-monitor --install` with no
`--broker` sends over the USB cable. With a broker set, a board on USB gets both, and the cable
goes on working when the broker can't be reached. The port is opened for each message and closed
again; while the setup app holds it, the program says `Resource busy` and tries again next minute.
On Linux your user must be in the group that owns the port (`dialout`; `uucp` on Arch).

**To update:** `pipx upgrade sticky-monitor`, then `sticky-monitor --install` again.
**To remove:** `sticky-monitor --forget`, `sticky-monitor --uninstall`, `pipx uninstall sticky-monitor`,
and delete `~/.config/sticky-monitor`.

## What is sent, and who can see it

The computer's name, CPU, GPU, memory, disk, battery, temperature, load, uptime and their history. With a broker,
anyone who can read `sticky/app/sysmon/#` there sees it, and it stays there until `--forget`.
Anyone who can publish there, or plug in a cable, can put a screen on your board. `mqtt://` is not
encrypted, the password included; use `mqtts://` unless the broker is on your own network.

## When nothing shows

`sticky-monitor --once` says what happened. The board reads the broker only while the app is on
screen, once a minute; when it can't, the app's empty screen says why.

| It says | Means |
|---|---|
| `Not authorized` | The broker refused the user or password |
| `certificate verify failed` | The broker's certificate is from your own CA: give `--ca` |
| `No route to host` (macOS, only when started at login) | Allow Python under System Settings, Privacy & Security, Local Network. A broker on the internet doesn't need it |
| `USB: no board on USB` | No board on the cable, or it isn't one the program knows: `STICKY_MONITOR_PORT=/dev/...` names the port |
| `USB: sysmon isn't installed` | The app isn't on that board yet |
| `USB: ... Resource busy` | Another program has the port (the setup app, a serial monitor) |
| `USB: another app is open` | The board keeps messages for the app on screen; open System Monitor |

## History

Each computer keeps its own: `~/.config/sticky-monitor/history.bin`, one file of a fixed size
(432 KB), a sample a minute for the last 30 days, the oldest overwritten. It never grows and
never holds more than 30 days. Every message carries, for each row with a percent, the last hour
(60 points), 24 hours (96 points of 15 minutes), 7 days (84 of 2 hours) and 30 days (90 of 8
hours), as averages and peaks. The board stores nothing; a computer that was off shows a gap.

## What each computer can show

| Row | Where |
|---|---|
| CPU, memory, disk, load, uptime | Every Mac and Linux computer |
| GPU | Macs (Apple silicon and others, from `ioreg`), Nvidia (`nvidia-smi`), AMD and others whose driver has `gpu_busy_percent`. Not Intel graphics on Linux |
| Temperature | Linux, from the kernel's sensors. Not macOS: it gives the processor's temperature to no program without administrator rights |
| Battery | A computer that has one |

The GPU's number is how busy it is at the moment of the sample, once a minute, so a short burst
between two samples isn't seen. A row a computer can't fill is left out.

**A Mac without a screen.** On macOS the program starts when you log in. After a restart it
waits until someone does, so turn on automatic login (System Settings, Users & Groups) on a Mac
that restarts unattended; that needs FileVault off. On Linux it starts at boot.

## The message

UTF-8 text, at most 4096 bytes, retained under `sticky/app/sysmon/<name>` or sent as `app_data`
with `channel` set to the name:

    title|time|when            the computer's name | its own clock, as text | UTC seconds (optional)
    label|value|percent|key    a row; percent 0..100 draws a bar, "-" none; key (optional): cpu, mem,
                               disk, batt, load or up, for the label in the board's language
                               (a key the app doesn't know, such as gpu or temp: the label as sent)
    @h|<row>|<avg>             the row's last hour: a character a point, oldest first
    @d|<row>|<avg>|<max>       24 hours; @w 7 days; @m 30 days

`<row>` is the row's number, from 0, in the order of the `label|...` lines. A character is 0..63
in `A-Za-z0-9-_` (percent = value x 100 / 63), `.` for no data. The app shows up to 8 rows; a
title of up to 39 bytes, a label of 23 and a value of 47. Memory is in GiB (a 16 GB computer reads
16), disk in GB as its maker counts them.

A reader skips what it doesn't know: `@` lines of a kind it doesn't know, lines that start with
`#` or `!`, and fields after the ones above. New things will be added that way. A message with an
older `when` than the one on screen is not taken. Anything that can send this can feed the app.

## Tests

    apps/sysmon/test/run.sh                      # the app, with a stand-in firmware, under the sanitizers
    python3 apps/sysmon/host/test_history.py     # the history file and the message made from it
