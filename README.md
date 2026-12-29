<h1 align="center">TCPSER · ELiTE RETRO BBS EDiTiON</h1>

<p align="center">
  <b>Put your Commodore 64 BBS on the Internet.</b><br>
  A hardened fork of <code>tcpser</code> that turns a USB-serial port into a Hayes modem over TCP/IP,<br>
  with a bot gate, IP blocklist, live dashboards, BBS watchdog and an RS232 adapter analyzer.
</p>

<p align="center">
  <a href="LICENSE"><img alt="License: GPL-2.0" src="https://img.shields.io/badge/license-GPL--2.0-blue"></a>
  <img alt="Version 1.6.1" src="https://img.shields.io/badge/version-1.6.1-ff2bd6">
  <img alt="Language: C" src="https://img.shields.io/badge/language-C-29f6ff">
  <img alt="Platforms" src="https://img.shields.io/badge/runs%20on-Linux%20%7C%20Raspberry%20Pi%20%7C%20macOS%20%7C%20BSD-26ff8f">
  <img alt="Hardware" src="https://img.shields.io/badge/C64-SwiftLink%20%7C%20Turbo232%20%7C%20GLINK232%20%7C%20userport-ffb020">
</p>

<p align="center">
  <img src="docs/img/web-dashboard.png" alt="TCPSER demo showing one active call, modem signals, traffic and recent events" width="900">
</p>

<p align="center"><sub>GENESiS-PROJECT // built for the FRoZEN FLoPPY BBS · modded by David Jacoby (david@unbreached.se) · original tcpser by Jim Brain</sub></p>

---

## Table of contents

- [How it works](#how-it-works)
- [Quick start](#quick-start)
- [Features](#features)
- [Dashboards](#dashboards)
- [Security](#security)
- [BBS recovery](#bbs-recovery)
- [Hardware, cabling and the analyzer](#hardware-cabling-and-the-analyzer)
- [Running as a service](#running-as-a-service) (config file, systemd, launchd)
- [Reference](#reference) (all options, environment variables, AT commands, S-registers, logs, signals)
- [Troubleshooting](#troubleshooting)
- [Documentation, structure, license](#documentation) — new here? read [`docs/getting-started.md`](docs/getting-started.md)

---

## How it works

tcpser sits between the Internet and the serial port. To the caller it is a telnet
host; to the BBS it is a Hayes modem that rings, answers `ATA`, raises carrier and
drops it on hang-up. Everything a caller sends is checked by the gate, rate limiter
and blocklist **before** a single byte reaches the serial port.

```mermaid
flowchart LR
    caller["Caller<br/>(telnet / SyncTERM / CGTerm)"]
    subgraph tcpser["tcpser"]
        direction LR
        gate["Bot gate<br/>BACKSPACE×2 or password<br/>rate limit · blocklist · allowlist"]
        modem["Hayes modem emulation<br/>RING · ATA · CONNECT · DCD/DTR<br/>AT commands · S-registers"]
        gate --> modem
        watch["BBS watchdog<br/>DTR pulse / BREAK"]
        modem -.-> watch
    end
    serial["USB-serial<br/>+ RS232 cartridge"]
    bbs["C64 BBS<br/>(CBase, Image, Color 64 …)"]
    caller -- "TCP :6400" --> gate
    modem -- "2400–38400 baud" --> serial --> bbs
    tcpser -.-> tui["Terminal dashboard (-M)"]
    tcpser -.-> web["Web dashboard + /metrics (-H)"]
    tcpser -.-> hooks["Webhooks (-e) · CSV log (-O) · gate hook (-E)"]
```

Flow of one call:

```mermaid
sequenceDiagram
    participant C as Caller
    participant T as tcpser
    participant B as C64 BBS
    C->>T: TCP connect
    T->>C: PETSCII banner (-P)
    C->>T: BACKSPACE BACKSPACE (or password)
    T->>C: ACCESS GRANTED (-G)
    T->>B: RING
    B->>T: ATA
    T->>B: CONNECT 2400 + DCD high
    C-->>B: session (telnet NVT negotiated, PETSCII passed through)
    B->>T: ATH0 / DTR drop
    T->>C: NO CARRIER, socket closed
```

---

## Quick start

**Try [1.6.1](docs/RELEASE-1.6.1.md)** · Explore the console with
`./tcpser demo` and open [127.0.0.1:8080](http://127.0.0.1:8080/).
Press **6** for the [rotating dashboard](http://127.0.0.1:8080/dashboard),
**5** for the PETSCII monitor and timeline, or **F3** for caller statistics. The demo uses sample calls and opens only a local
web port. Stop it with Ctrl-C.

After `make`, run `./tcpser` to check the default config and exit. It uses
`TCPSER_CONFIG` if set, otherwise the first available `./tcpser.conf`,
`/etc/tcpser/tcpser.conf` or `/usr/local/etc/tcpser/tcpser.conf`. Without a
config it shows help. To start the modem, run `./tcpser --config FILE`
or give explicit modem options. Both paths validate before opening logs
or sockets.

**Testing a real modem session without hardware?** Run `make`, then
`./tcpser -v 25232 -p 6400 --listen-bind 127.0.0.1 -x -H 8080`.
Open [the local console](http://127.0.0.1:8080/) and follow the
[three-terminal walkthrough](docs/getting-started.md#2-try-it-without-hardware).
The caller, emulator and web ports all stay on this machine.
For a public BBS, the caller port defaults to all IPv4 interfaces.

```bash
# 1. Build (gcc + make; Linux, macOS, Raspberry Pi OS, BSD)
make

# 2. Find the right settings for your cartridge and cable
./tcpser -d /dev/ttyUSB0 -s 2400 -Z

# 3. Host the BBS on TCP 6400 with the BACKSPACE×2 bot gate
./tcpser -d /dev/ttyUSB0 -s 2400 -p 6400 -x

# 4. Same, with the terminal dashboard, log file and connection log
./tcpser -d /dev/ttyUSB0 -s 2400 -p 6400 -x -M -L tcpser.log -O connections.csv
```

Call yourself from another machine with `telnet <host> 6400` (or SyncTERM / CGTerm
for proper PETSCII), press BACKSPACE twice, and your BBS should answer.

**Test** with `make check` (drives a full modem session, the gates, the web dashboard,
CLI validation and a pty port-loss scenario against the built binary) or
`make check-asan` and `make check-tsan` (same suite against AddressSanitizer/UBSan and ThreadSanitizer builds; need clang).
Run `sh tests/install.sh` for a temporary install and upgrade check. The
[optional browser test](tests/console.cjs) uses Chrome and `playwright-core`.

**Install system-wide** with `sudo make install` (binary to `/usr/local/bin`, man page,
PETSCII screens and service files to `/usr/local/share/tcpser/`; override with
`PREFIX=`). Back up your BBS data first. Reinstall keeps existing screens
and config. Changed templates are installed alongside them as `.new`.
`sudo make uninstall` removes the binary, man page and matching unmodified
templates. It leaves local screens, edited files and the blocklist in place.

**Package a release.** From a Git checkout, run `sh tools/package.sh` to
build the committed revision in a temporary directory. The source archive,
native binary bundle and checksums go into `dist/<version>/`. Supply a tag
to package a specific release.

**Requirements:** a USB-serial adapter (FTDI recommended) and a C64 RS232 cartridge:
SwiftLink-232, CMD Turbo232, GGLABS GLINK232, or a userport adapter with a MAX232
level shifter. No libraries beyond libc and pthreads.

---

## Features

| | |
|---|---|
| 🛡️ **Bot gate** | Callers must press BACKSPACE twice (`-x`) or type a password (`-k`) before the modem rings. Scanners and bots never touch the serial port. |
| 🚫 **Blocklist / allowlist** | Persistent IP blocklist with automatic blocking after N gate failures, per-IP rate limiting, and an allowlist for friends who are never blocked or rate limited. |
| 📟 **Terminal dashboard** | Full-screen monitor (`-M`): link state, activity LEDs, hex + ASCII traffic, connection history, hotkeys to hang up or block. |
| 🌐 **Web dashboard + metrics** | `-H` serves a live page (Server-Sent Events), a JSON API and a Prometheus `/metrics` endpoint. Binds to loopback by default. Remote binds require a token. |
| 🔔 **Webhooks** | Discord, Slack, ntfy or any JSON endpoint on connect, disconnect, gate failure and block. Keep webhook URLs in a private config file to avoid command-line exposure. |
| 🐕 **BBS watchdog** | Detects a hung BBS after an ungraceful disconnect and pulses DTR / sends BREAK so the 6551 sees carrier loss. Max-session timer against line hogging. |
| 🔌 **USB resilience** | Survives the adapter disappearing: waits for the device and reopens it, no restart. |
| 🩺 **RS232 analyzer** | `-Z` detects the baud rate from the BBS init, maps DTR/RTS wiring, verifies an `OK` exchange and recommends flags. A C64-side companion lives in [`c64/`](c64/). |
| 🎨 **PETSCII screens** | Pre-connect banner and access-granted screens (`.seq`), with random banner rotation from a directory. |
| 📈 **Logging** | CSV connection log (mode 0600), persisted counters, log rotation on SIGHUP, hex traces per direction. |
| 🖧 **Multi-line** | Several `-d`/`-v` modems behind one or more TCP ports (`-p 6400:0,1 -p 6401:2`). |
| 🔒 **Hardened build** | Stack protector, FORTIFY, PIE, full RELRO; constant-time secret compares; fuzzed parsers; no shell in any exec path. |

---

## Dashboards

<table>
<tr>
<td width="50%" valign="top">

**Terminal (`-M`)** — a small operations wall for the gateway, on stderr,
over SSH, on a Pi. From the top: system line with an ON AIR lamp, a row of
counters, then the two things you look at first: a **SESSION** banner that
says ONLINE or STANDBY in block letters (caller, duration and bytes under it,
a scanner sweeping while the line waits) beside a **LINES** panel with the
eight lights of a Hayes modem for every line (MR TR SD RD OH CD AA HS; SD and
RD flicker with the traffic). Below them a **DATA FLOW** diagram (callers →
shield → gate → modem → C64) whose arrows move while bytes do and whose
stages light up on a drop or a failed gate, a throughput graph (bytes per
second, last minute) beside calls per hour (24 h), live hex + text traffic,
recent callers and the
EVENTS pane. `G` opens a full-screen graphs page (throughput, traffic per
minute, calls, top sources); `B` the blocklist and allowlist. Drawn on a
diffed cell buffer: no flicker, a few bytes per refresh on a quiet screen,
and a frozen SSH session can never stall the modem. Adapts from 60×16 up: a
taller or wider terminal shows more panels, a small one keeps lines and
traffic. Colours follow the terminal (256 / 16 / mono, `NO_COLOR` honoured);
glyphs fall back to ASCII outside UTF-8 locales or with `TCPSER_TUI_ASCII=1`;
`P` (or `TCPSER_TUI_PHOSPHOR=color|green|amber|white`) picks the palette.
Destructive hotkeys ask `y/N`.

| Key | Action |
|-----|--------|
| `H` | Hang up the caller on the marked line |
| `R` | Reset the marked line's modem (same as `ATZ`) |
| `0`–`7` | Mark a line for `H` and `R` on a multi-line BBS (default: the line with a caller) |
| `A` | Allow the caller (or the latest one): never blocked or rate limited |
| `G` | Graphs page |
| `B` | Blocklist + allowlist page (`X` there removes the last allowlist entry) |
| `U` | Clear all timed blocks |
| `M` | Maintenance on / off (asks Y/N): new callers get the maintenance screen and never reach the BBS |
| `P` | Palette: colour / green / amber / white |
| `?` | Help page |
| `S` / `Esc` | Back to the main screen / repaint |
| `Q` | Quit (hangs up callers, saves stats) |

</td>
<td width="50%" valign="top">

**Web (`-H port`)** — works without `-M`. A 5250-style terminal console: a
fixed-column line list (carrier, caller, duration, bytes, DCD/DTR), activity
charts drawn with terminal-style blocks (calls and gate failures per hour for 24 h,
bytes in and out per minute for 60 min), totals, recent callers, a live
traffic feed with PETSCII / ASCII / hex views, the blocklist and system
events, updated every 2 s over Server-Sent Events. Use keys 1–5 for Status
(F2), Callers (F3), Traffic (F4), Security (F6) and Monitor (5).
Press **6** to open the [full-screen dashboard](#full-screen-dashboard).
F5 refreshes the screen. Other shortcuts include F7 palette (colour / green / amber / white), F8 hang
up, F9 clear timed blocks, F12 sign out and revoke this session. Confirm
with Y or N, or tap the buttons. The timer starts when the BBS answers. With multiple callers, F8 takes you to
the line controls so you can choose whom to disconnect. Name it with `TCPSER_DASH_NAME="My BBS"`.

| Endpoint | Returns |
|----------|---------|
| `/` | console and sign-in form |
| `/dashboard` | read-only display with rotating panels |
| `/api/dashboard` | display data with line states, aggregate counts and 60 one-second traffic samples |
| `/api/status` | Lines with timelines, gate, stats, analytics, history, traffic, blocklist and events |
| `/api/screen/N` | Current 40×25 frame for line N when enabled, operator only |
| `/api/events` | SSE `status` events every 2 s |
| `/metrics` | Prometheus text (`tcpser_*`, `tcpser_line_connected`, `tcpser_line_state` and `tcpser_line_attached`) |
| `POST /api/login`, `POST /api/logout` | create or revoke a browser session |
| `POST /api/line/N/hangup`, `POST /api/unblock` | hang up a line or clear all timed blocks |
| `POST /api/maintenance/on`, `POST /api/maintenance/off` | pause or resume incoming calls on all ports, operator only |
| `POST /api/allow/IP`, `POST /api/unallow/IP` | add or remove a trusted IPv4 address |

Each line reports `state` (`idle`, `gating`, `ringing`, `dialing` or
`connected`), `link`, `direction`, `reason`, `ports`, `caller_port` and `gate`.
The legacy top-level `gate` and `listen_port` describe the first line and
first port. `dcd` reflects the commanded signal, including `&C0` and `-I`.

POSTs require `X-Requested-With: tcpser`. Sign-in sends `X-Tcpser-Token`.
Scripts can send this header directly to the API or `/metrics`.
For hangup, send the line’s `call_id` from `/api/status` in `X-Tcpser-Call`
to cancel the action if the call has changed (HTTP 409).

Binds `127.0.0.1`. See [Security](#security) before exposing it. The page lives
in `src/web/` and is embedded into the binary at build time.

</td>
</tr>
</table>

<p align="center">
  <img src="docs/img/terminal-dashboard.png" alt="tcpser terminal dashboard: counters, data flow diagram, throughput and call graphs, lines, hex traffic, recent callers, events" width="900">
</p>
<p align="center">
  <img src="docs/img/terminal-standby.png" alt="tcpser terminal dashboard waiting for a call: STANDBY banner with scanner, modem lights idle" width="900">
</p>
<p align="center">
  <img src="docs/img/terminal-graphs.png" alt="tcpser terminal dashboard, graphs page: throughput per second, traffic per minute, calls per hour, top sources" width="900">
</p>
### Full-screen dashboard

Open [`/dashboard`](http://127.0.0.1:8080/dashboard) on the console host or
press **6**. The top half tracks modem lines, connected time, traffic and
totals. With one modem, **Current call** shows the start time, duration and
bytes transferred. After hangup, the last call summary stays visible until
the next answer. The lower panels rotate through calls, caller patterns,
security, line events and daily records. Multiple modems appear in groups of up to four.

- **Daily** compares answered calls with busy attempts for the last 7, 30 or
  90 days. See today's line use, the longest call, the busiest date and
  the peak over 24 hours. Use `--stats FILE` to keep records across restarts.
- Select **Idle screen** or press **I** to preview the station name, records
  and pixel artwork. Move the pointer, tap or press a key to return.
  **Display** sets the idle delay and enables optional modem sounds.
  A new call automatically brings back the dashboard.
- In the console, **F6 Security → Pause calls** sends new callers a
  maintenance screen while current calls continue. See the [setup and
  counting rules](docs/RELEASE-1.6.1.md).

- **F** toggles full screen. If the browser declines, the display fills
  the window. Move the pointer or press a key to bring the controls back.
- **←** and **→** select panels. **Pause** holds the panel while live data
  keeps updating. Choose 10, 15, 30 or 60 seconds between changes. The
  default is 15 seconds. Reduced-motion mode starts paused.
- The display polls every two seconds. A lost connection dims the numbers
  and shows **Reconnecting**. Use a viewer session on a shared screen.
  The display omits addresses, raw logs, PETSCII screens and message content.
  Anyone with keyboard access can still navigate to the console and use
  the signed-in account's permissions.

![A single live call alongside daily call volume and BBS records](docs/img/web-daily.png)

### Monitor and caller statistics

Press **5** and choose a line to see the last 12 state changes, the time
spent in each state and the last disconnect reason. Setup time measures
ring to answer for incoming calls and dial to connect for outgoing calls.

Add `--web-screen` to a loopback web console with an operator token for a
live approximation of the BBS display. The preview reads BBS output on
answered incoming calls. **Echoed text and messages can be private.**
The server clears the frame at hangup. Traffic previews have a separate
switch. See [the screen controls and privacy notes](docs/RELEASE-1.6.0.md).

F3 summarizes up to 256 completed incoming calls since startup. It counts
unique and returning IPs, average and longest sessions, and starts by hour
on the server. An address can represent multiple people.

<p align="center">
  <img src="docs/img/web-monitor-1.6.1.png" alt="Line monitor with PETSCII BBS output and call timeline" width="900">
</p>
<p align="center">
  <img src="docs/img/web-traffic-1.6.1.png" alt="PETSCII traffic between the demo BBS and its caller" width="900">
</p>
<p align="center">
  <img src="docs/img/web-dashboard-mobile-1.6.1.png" alt="The console on a phone, with the current call above the activity charts" width="300">
</p>

---

## Security

Everything below runs **before** any byte reaches the serial port.

| Mechanism | Flag / setting | Notes |
|-----------|----------------|-------|
| Receive only | `--receive-only` | Refuse ATD and redial on this and subsequent lines. Use `--allow-dial` to restore outbound dialing on a later line. |
| BACKSPACE×2 gate | `-x` | accepts 0x08, 0x14 (PETSCII DEL) and 0x7F |
| Password gate | `-k secret` or `-k env:VAR` | Compared case-insensitively with bit 7 stripped (so PETSCII and ASCII callers type the same thing; pick a long password, not a mixed-case one), constant-time compare, guesses capped and throttled per connection; `env:` keeps it out of `ps` |
| Gate timeout / failures | `-W 20` · `-F 3` | after `-F` failures the IP is blocked permanently |
| Rate limiting | built in | 5 s minimum between attempts from one IP; five rate-limited attempts in a row earn a 10-minute timed block (not written to the file; `U` / F9 clears them) |
| Blocklist | `TCPSER_BLOCKLIST=/var/lib/tcpser/tcpser.blocklist` | one IPv4 per line, `#` comments, atomic append, reloaded on change |
| Allowlist | `TCPSER_ALLOWLIST=…` | trusted IPs are never blocked or rate limited |
| Gate hook | `-E gate_success_log` | a script **name** in `/usr/local/tcpser/scripts/`; runs detached, caller IP in `TCPSER_PEER_IP`; see [`samples/scripts/README.md`](samples/scripts/README.md) |
| Web dashboard exposure | `TCPSER_DASH_BIND` · `TCPSER_DASH_TOKEN` · `TCPSER_DASH_TRAFFIC` | The console defaults to loopback without a token. Other bind addresses require one. Traffic previews require both loopback and a token. They can include BBS login details. |
| ip232 (`-v`) listener | `TCPSER_IP232_BIND` | the emulator side is the *trusted* modem channel: loopback by default, never expose it unprotected |

```bash
# Local console with a fresh token. Store the value in your password manager.
export TCPSER_DASH_TOKEN=$(openssl rand -hex 24)
tcpser -d /dev/ttyUSB0 -s 2400 -p 6400 -x -H 8080
```

Open `http://127.0.0.1:8080/` and enter the token. For remote access, keep
tcpser on loopback behind an authenticated [TLS proxy](samples/nginx/tcpser.conf).
The console uses an HttpOnly, SameSite=Strict session cookie. Older `?token=`
links still work, but can leave secrets in history and proxy logs. Prefer
the form. Browser sessions expire after eight hours. F12 invalidates the
current session and stops its event streams. Set a distinct
`TCPSER_DASH_VIEW_TOKEN` to give someone read-only access. Viewers can see
caller IPs, line metadata and metrics. The server withholds payloads and
rejects administrative actions. Rotate compromised tokens and restart tcpser.

Deployment hardening (unprivileged systemd unit, nginx + TLS, fail2ban jails for the
modem port and the dashboard, firewall rules) is in [`samples/`](samples/README.md)
and [`docs/SECURITY_GUIDE.md`](docs/SECURITY_GUIDE.md). See the [December review and upgrade notes](docs/REVIEW-2026-12-20.md) for recent fixes and remaining work.

---

## BBS recovery

| | |
|---|---|
| **Watchdog** (`-w 120`, `0` = off) | If no serial data arrives from the BBS within the timeout after a disconnect, tcpser pulses DTR (500 ms) so the 6551 reports carrier loss; after three pulses it sends a serial BREAK. Resets when the BBS talks. Works with CBase's `chkcarr`. |
| **Consecutive no-answer** | Three callers in a row getting no answer triggers a DTR pulse. |
| **Max session** (`-m 60`) | Disconnects a caller after N minutes. `0` = unlimited. |
| **USB reconnect** | If the adapter vanishes, the current caller gets NO CARRIER and tcpser waits for the device node to come back and reopens it (warning once a minute). |
| **DTR grace** | DTR drops in the first seconds after CONNECT are ignored so a BBS reset sequence cannot hang up a fresh call. |
| **ATZ keeps your wiring** | `ATZ` / `AT&F` restore the profile given with `-i` and `-I` (inverted DCD, `&C0`, `&K3`), not factory defaults. |

---

## Hardware, cabling and the analyzer

### Supported adapters

| Adapter | Chip | Max baud |
|---------|------|----------|
| SwiftLink-232 | 6551 ACIA | 38400 |
| CMD Turbo232 | 6551 + extension register | 230400 |
| GGLABS GLINK232 | SwiftLink-compatible (3 BOM variants) | 38400 |
| Userport adapters | software UART | 300–2400 |
| UP9600 mod | CIA shift register | 9600 |

All 6551-based cartridges **disable their receiver while DCD is inactive**. tcpser
drives DCD from the PC's DTR line and asserts it on carrier. If your BBS expects DCD
while idle, pass `-i "&C0"`; if the adapter inverts it, pass `-I`.

### Cable

```
   PC (USB-serial)        C64 cartridge
        TXD ─────────────── RXD
        RXD ─────────────── TXD
        RTS ─────────────── CTS
        CTS ─────────────── RTS
        DTR ─────────────── DCD      ← tcpser signals carrier here
        DCD ─────────────── DTR
        GND ─────────────── GND
```

A 3-wire cable (TX/RX/GND) works with `-i "&D0"`, but tcpser then cannot see the
C64 hanging up.

### Analyzer (`-Z`)

```bash
tcpser -d /dev/ttyUSB0 -s 2400 -Z
```

| Step | You | It |
|------|-----|----|
| 1 | start (or restart) the BBS so it sends its AT init | listens at each baud rate and picks the one that yields valid AT commands |
| 2 | nothing | toggles DTR/RTS and watches which inputs move: detects null-modem cross-wiring and 3-wire cables |
| 3 | nothing | sends `OK` and checks the BBS accepts it |
| report | | infers the cartridge type and prints a recommended command line |

Flow control and parity are not probed; the `&K` suggestion is a heuristic to verify.

<p align="center">
  <img src="c64/shot.png" alt="TCPSER LINK ANALYZER on the C64: live 6551 registers and cable lines" width="384">
  <img src="c64/shot-log.png" alt="TCPSER LINK ANALYZER log page: hex dump and text of what tcpser sent" width="384"><br>
  <sub><a href="c64/">c64/tcpser-link.prg</a>: the C64-side companion. Live 6551 registers decoded to cable DCD/DSR/DTR/RTS, send <code>AT</code> and read tcpser's <code>OK</code> on the C64, toggle DTR/RTS to map the wiring, and a log page with everything tcpser sent. Four pages (F1–F7), runs on hardware or in VICE against a live tcpser over ip232.</sub>
</p>

---

## Running as a service

**Configuration file.** Everything that can be given on the command line can live
in a file, one `key = value` per line with a `[line]` section per modem. Keys are
the long option names. `tcpser help config` prints a commented template:

```ini
listen     = 6400
log-level  = 4
log-file   = /var/log/tcpser/tcpser.log
web        = 8080

[line]
device         = /dev/ttyUSB0
speed          = 2400
backspace-gate = yes
banner         = /usr/local/share/tcpser/prelogin.seq
```

```bash
tcpser check --config /etc/tcpser/tcpser.conf   # validate only, exit 0/2
tcpser doctor --config /etc/tcpser/tcpser.conf  # also probe ports and device access
tcpser --config /etc/tcpser/tcpser.conf -l 7    # flags after the file override it
```

**Linux (systemd)** — the unit reads `/etc/tcpser/tcpser.conf`, checks it before
starting, and runs tcpser as an unprivileged user with a writable state directory
for the blocklist and stats:

```bash
sudo useradd --system --no-create-home --shell /usr/sbin/nologin -G dialout tcpser
sudo install -d /etc/tcpser && sudo cp -n /usr/local/share/tcpser/tcpser.conf /etc/tcpser/
sudo nano /etc/tcpser/tcpser.conf        # device, speed, port, gate, screens
sudo cp /usr/local/share/tcpser/tcpser.service /etc/systemd/system/
sudo systemctl enable --now tcpser
```

Secrets (dashboard token, `password = env:TCPSER_GATE_PASSWORD`) go in `/etc/tcpser/tcpser.env`.
The hardened variant and an installer are in [`samples/systemd/`](samples/systemd/) and
[`samples/deployment/install_secure.sh`](samples/deployment/install_secure.sh).

**macOS (launchd)**

```bash
sudo cp /usr/local/share/tcpser/com.tcpser.bbs.plist /Library/LaunchDaemons/   # edit paths first
sudo launchctl load /Library/LaunchDaemons/com.tcpser.bbs.plist
```

Both restart tcpser automatically. `kill -HUP` reopens the log file (logrotate),
`kill -USR1` dumps statistics.

---

## Reference

<details>
<summary><b>All command-line options</b> (also <code>tcpser -h</code> and <code>man tcpser</code>)</summary>

Every option has a short flag, a long flag and a config-file key of the same name.
Options are validated at startup: a bad value prints a message and exits with code 2.
`tcpser check [options]` validates and prints the resolved configuration without
starting. Speed, init string and gate settings propagate to later `-d`/`-v` lines.
The tables below are generated from the binary (`make docs`).

<!-- options:begin -->

**General**

| Option | Config key | Description |
|--------|------------|-------------|
| `--config FILE` | `config` | Read options from a config file (`key = value`, one per line, `[line]` sections for each modem; `tcpser help config` prints a template). Place overrides after `--config FILE`. |
| `-h`, `--help` | `help` | Help. `tcpser help config` prints a config template, `help markdown` / `help man` the option tables. |
| `-V`, `--version` | `version` | Print the version and exit. |

**Serial**

| Option | Config key | Description |
|--------|------------|-------------|
| `-d`, `--device DEVICE` | `device` | Serial device, e.g. `/dev/ttyUSB0`. Repeat (or mix with `-v`) for a multi-line BBS; each `-d`/`-v` starts a new line. |
| `-v`, `--ip232 PORT` | `ip232` | Virtual RS232 over TCP (ip232 mode, e.g. VICE). Binds `127.0.0.1`; set `TCPSER_IP232_BIND` / `--ip232-bind` to expose it (whoever reaches this port controls the modem, so firewall it). |
| `-s`, `--speed SPEED` | `speed` | Serial port speed (default 38400; standard rates 300–230400). |
| `-S`, `--connect-speed SPEED` | `connect-speed` | Speed reported in the `CONNECT` message (default = `--speed`). |
| `-i`, `--init STRING` | `init` | Modem init string without `AT`, e.g. `-i "&C0&K3S0=1"`. `ATZ` and `AT&F` restore it. |
| `-I`, `--invert-dcd` | `invert-dcd` | Invert the DCD line. |
| `-b`, `--baud-menu LIST` | `baud-menu` | On-connect caller speed menu for CBase: `speed=pokeval` pairs, e.g. `-b 2400=6,9600=8,38400=10`. The caller picks a speed, tcpser sends `POKE 838,pokeval` to CBase and retunes the serial port. |

**Network**

| Option | Config key | Description |
|--------|------------|-------------|
| `-p`, `--listen PORT[:MODEMS]` | `listen` | TCP listen port (default 6400, all modems). Repeatable; `-p 23:0,1 -p 64128:2` routes ports to specific lines. |
| `--receive-only` | `receive-only` | Reject ATD and redial with ERROR on this line. Incompatible with outbound --direct. Inherited by subsequent lines. |
| `--allow-dial` | `allow-dial` | Permit dialling again after --receive-only. Equivalent to receive-only = no. |
| `--listen-bind ADDR` | `listen-bind` | IPv4 address for all caller ports (default `0.0.0.0`). Use `127.0.0.1` for local testing. Also `TCPSER_LISTEN_BIND`. |
| `-n`, `--phonebook NUM=HOST:PORT` | `phonebook` | Phone book entry for `ATD<number>`, e.g. `-n 5551212=bbs.example.com:23`. Repeatable. |
| `-D`, `--direct HOST:PORT` | `direct` | Direct connection to `HOST:PORT` (`:` alone = receiver mode). |

**Security / bot gate**

| Option | Config key | Description |
|--------|------------|-------------|
| `-x`, `--backspace-gate` | `backspace-gate` | Require BACKSPACE twice before the modem rings (bots never send it). |
| `-k`, `--password PASSWORD` | `password` | Require a password before the modem rings (1–63 printable ASCII characters, case insensitive). `-k env:VAR` reads it from the environment so it never shows in `ps`. |
| `--no-gate` | `no-gate` | No gate on this line. A further `-d`/`-v` line inherits the gate of the line before it; this switches it off again. In a config file, `backspace-gate = no` does the same. |
| `-W`, `--gate-timeout SECONDS` | `gate-timeout` | Gate timeout in seconds (default 20, max 300). |
| `-F`, `--gate-fails COUNT` | `gate-fails` | Gate failures before the caller's IP is blocked permanently (default 3, range 1–100). |
| `-P`, `--banner FILE\|DIR` | `banner` | Pre-connect PETSCII banner; a directory rotates banners randomly. |
| `-G`, `--granted FILE` | `granted` | Access-granted screen sent after the gate. |
| `-E`, `--gate-hook NAME` | `gate-hook` | Gate-success hook: a script NAME (not a path) inside `/usr/local/tcpser/scripts/`; gets the caller IP in `TCPSER_PEER_IP`. |

**Event screens**

| Option | Config key | Description |
|--------|------------|-------------|
| `-a`, `--answer-local FILE` | `answer-local` | Sent to the C64 on answer. |
| `-A`, `--answer-remote FILE` | `answer-remote` | Sent to the caller on answer. |
| `-c`, `--connect-local FILE` | `connect-local` | Sent to the C64 on connect. |
| `-C`, `--connect-remote FILE` | `connect-remote` | Sent to the caller on connect. |
| `-N`, `--no-answer FILE` | `no-answer` | Sent to the caller when nobody answers. |
| `-B`, `--busy FILE` | `busy` | Sent to the caller when every line is busy. |
| `--maintenance` | `maintenance` | Send a maintenance screen to new callers on all ports. An operator can resume calls from the console. |
| `--maintenance-file FILE` | `maintenance-file` | Optional raw text or PETSCII screen for maintenance mode. Uses `--busy-hold`. Setting a file alone leaves calls enabled. |
| `--busy-hold SECONDS` | `busy-hold` | How long a caller who got the busy screen stays connected before tcpser hangs up (default 8 s, 0 = at once, max 60). Terminal programs print their own "disconnected" line when the call drops, which scrolls a full-screen picture; the hold gives the caller time to see it first. |
| `-T`, `--timeout-screen FILE` | `timeout-screen` | Sent to the caller on inactivity timeout. |

**Logging**

| Option | Config key | Description |
|--------|------------|-------------|
| `-l`, `--log-level 0-7` | `log-level` | Log level: 0 none, 1 fatal … 4 info … 7 trace (default 0). |
| `-L`, `--log-file FILE` | `log-file` | Log file (SIGHUP reopens it for logrotate). |
| `-t`, `--trace FLAGS` | `trace` | Hex traces: `m`/`M` modem in/out, `s`/`S` serial in/out, `i`/`I` IP in/out (lower = in, upper = out). |
| `-O`, `--connlog FILE` | `connlog` | Connection CSV log (created mode 0600). |
| `-Y`, `--stats FILE` | `stats` | Persist counters, records, recent call history and 90 days of activity (saved every 60 s and on exit). |

**Recovery / limits**

| Option | Config key | Description |
|--------|------------|-------------|
| `-w`, `--watchdog SECONDS` | `watchdog` | BBS watchdog: toggle DTR if the BBS does not re-arm after a disconnect (default 120 s, 0 = off, max 600). |
| `--answer-timeout SECONDS` | `answer-timeout` | How long the BBS may take to answer a ringing call before the caller gets the no-answer screen (default 10 s, max 120). With `S0=n` auto-answer the wait is extended to cover `n` rings. |
| `-m`, `--max-session MINUTES` | `max-session` | Maximum session time in minutes (default 0 = unlimited). |

**Monitoring / notify**

| Option | Config key | Description |
|--------|------------|-------------|
| `-M`, `--monitor` | `monitor` | Terminal dashboard on stderr (needs a tty). `TCPSER_TUI_PHOSPHOR`, `TCPSER_TUI_ASCII` and `NO_COLOR` tune it. |
| `-H`, `--web PORT` | `web` | Web console and Prometheus `/metrics` on `PORT`. Binds `127.0.0.1` unless `--web-bind` says otherwise. |
| `--web-bind ADDR` | `web-bind` | IPv4 address of the web console (default `127.0.0.1`). Non-loopback addresses require a token. Use a TLS proxy for remote access. Also `TCPSER_DASH_BIND`. |
| `--web-token TOKEN` | `web-token` | Require a web console token (1–127 letters, digits, `-`, `_`, `.`). Prefer the environment variable because command-line tokens are visible in `ps`. Also `TCPSER_DASH_TOKEN`. |
| `--web-view-token TOKEN` | `web-view-token` | Separate token for read-only access to console metadata and metrics. Requires a distinct operator token. Prefer the environment. Also `TCPSER_DASH_VIEW_TOKEN`. |
| `--web-host NAME[,NAME]` | `web-host` | Host names the web console answers to when no token is set (comma separated). Without a token it otherwise accepts only an IP address or `localhost` in the `Host` header, which stops DNS-rebinding attacks from web pages. Also `TCPSER_DASH_HOST`. |
| `--web-screen` | `web-screen` | Show BBS output for incoming calls in the operator console. Requires loopback and an operator token. Echoed data can be private. |
| `--no-web-screen` | `no-web-screen` | Disable the screen preview. Equivalent to web-screen = no. |
| `--web-traffic` | `web-traffic` | Include session content in the web traffic feed. Requires a token and a loopback web listener. BBS logins may be visible. Also `TCPSER_DASH_TRAFFIC`. |
| `--no-web-traffic` | `no-web-traffic` | Disable web payload previews. In a config file, `web-traffic = no` does the same. |
| `--name NAME` | `name` | BBS name shown in the web console header. Also `TCPSER_DASH_NAME`. |
| `-e`, `--webhook URL` | `webhook` | Webhook URL for connection events (Discord, Slack, ntfy or plain JSON POST). Repeatable, up to 8. |
| `--phosphor color\|green\|amber\|white` | `phosphor` | Terminal dashboard palette: `color` (default, the 5250 colour display) or the one-colour phosphors `green`, `amber`, `white`. Also `TCPSER_TUI_PHOSPHOR`. |
| `--ascii` | `ascii` | Draw the terminal dashboard with ASCII glyphs even in a UTF-8 locale. Also `TCPSER_TUI_ASCII`. |

**Files**

| Option | Config key | Description |
|--------|------------|-------------|
| `--blocklist FILE` | `blocklist` | Absolute path to the persistent IP blocklist (default `tcpser.blocklist` in the working directory). Also `TCPSER_BLOCKLIST`. |
| `--allowlist FILE` | `allowlist` | Absolute path to the list of IPs exempt from blocks and rate limits. They still pass the gate (default `tcpser.allowlist` in the working directory). Also `TCPSER_ALLOWLIST`. |
| `--ip232-bind ADDR` | `ip232-bind` | Bind address of the `-v` (ip232) listener (default `127.0.0.1`). Also `TCPSER_IP232_BIND`. |
| `-Z`, `--analyze` | `analyze` | RS232 analyzer: diagnose adapter wiring (needs `-d`). |
<!-- options:end -->

</details>

<details>
<summary><b>Environment variables</b></summary>

| Variable | Effect | Default |
|----------|--------|---------|
| `TCPSER_BLOCKLIST` | blocklist file | `tcpser.blocklist` in the working directory |
| `TCPSER_ALLOWLIST` | allowlist file | `tcpser.allowlist` in the working directory |
| `TCPSER_LISTEN_BIND` | bind address of all caller ports | `0.0.0.0` |
| `TCPSER_DASH_BIND` | web dashboard bind address | `127.0.0.1` |
| `TCPSER_DASH_TOKEN` | require sign-in on the dashboard | none |
| `TCPSER_DASH_VIEW_TOKEN` | separate read-only token, requires the operator token | none |
| `TCPSER_DASH_HOST` | host names the dashboard answers to without a token (it otherwise accepts only an IP address or `localhost` in `Host`, against DNS rebinding) | none |
| `TCPSER_DASH_TRAFFIC` | `1`, `true`, `yes` or `on` enables web payloads. `--no-web-traffic` overrides this. | off |
| `TCPSER_DASH_NAME` | BBS name shown in the dashboard header | `TCPSER` |
| `TCPSER_IP232_BIND` | bind address of the `-v` listener | `127.0.0.1` |
| `TCPSER_TUI_PHOSPHOR` | terminal dashboard palette `color`/`green`/`amber`/`white` | `color` |
| `TCPSER_TUI_ASCII` | `1` = ASCII glyphs in the terminal dashboard | off |

Each has a long option / config key (`--blocklist`, `--web-bind`, `--web-token`, `--web-view-token`, `--web-traffic`,
`--name`, `--listen-bind`, `--ip232-bind`, `--phosphor`, `--ascii`) that takes precedence over the variable.

</details>

<details>
<summary><b>AT commands and S-registers</b></summary>

| Command | Effect |
|---------|--------|
| `ATA` | answer |
| `ATD<number>` / `ATDL` | dial (TCP connect) / redial |
| `ATH0` / `ATH1` | hang up / off-hook |
| `ATO` | back to online data mode |
| `ATE0/1` · `ATQ0/1` · `ATV0/1` | echo · quiet · numeric/verbose |
| `ATX0`–`ATX4` · `ATW0`–`ATW2` | result-code level · connect message format |
| `ATZ` · `AT&F` | restore the operator profile (`-i`, `-I`) |
| `AT&C0/1` | DCD always on / follows carrier |
| `AT&D0/1/2` | DTR drop: ignore / command mode / hang up |
| `AT&K0/3/4` | flow control: none / RTS-CTS / XON-XOFF |
| `ATS<n>=<v>` · `ATS<n>?` | set / query S-register (0–255) |
| `A/` · `+++` | repeat last command · escape with guard time |

| Register | Purpose | Default |
|----------|---------|---------|
| S0 | rings before auto-answer (0 = never) | 0 |
| S2 | escape character | 43 (`+`) |
| S3 / S4 / S5 | CR / LF / backspace | 13 / 10 / 8 |
| S7 | carrier wait (s) | 50 |
| S12 | escape guard time (1/50 s) | 50 |
| S30 | inactivity timeout (10 s units) | 0 |

</details>

<details>
<summary><b>Connection log, statistics, signals, telnet, ip232</b></summary>

**Connection log** (`-O`): append-only CSV, one line per event.

```csv
timestamp,ip,result,duration,bytes_in,bytes_out
2026-04-03 14:30:22,192.168.1.50,CONNECTED,0,0,0
2026-04-03 14:35:10,192.168.1.50,HANGUP,288,4096,8192
2026-04-03 14:37:15,10.0.0.99,GATE_FAIL,0,0,0
```

Results: `CONNECTED`, `HANGUP`, `BLOCKED`, `RATE_LIMITED`, `GATE_FAIL`, `NO_ANSWER`.

**Statistics** (`-Y file`): counters are saved every 60 s and on shutdown, restored on start.

**Signals**

| Signal | Action |
|--------|--------|
| `SIGHUP` | reopen the log file |
| `SIGUSR1` | dump statistics to stderr |
| `SIGTERM` / `SIGINT` | graceful shutdown: NO CARRIER to callers, stats saved |

**Telnet:** when a caller speaks telnet (IAC), tcpser negotiates echo, binary mode and
terminal type/speed; PETSCII passes through untouched.

**ip232 mode** (`-v port`): for VICE / WinVICE virtual RS232. The listener is the
trusted modem side; it binds loopback by default.

```bash
tcpser -v 25232 -s 38400 -p 6400 -x
```

</details>

---

## Troubleshooting

<details>
<summary><b>No data from the BBS at any baud rate</b></summary>

TX/RX are probably swapped: try a null-modem adapter. Check the cartridge is seated
and try another USB-serial adapter (FTDI is the most reliable). Run `-Z`.
</details>

<details>
<summary><b>The BBS gets RING but never answers</b></summary>

Enable auto-answer in the init string (`-i "S0=1"`) or let the BBS answer with `ATA`.
Check DCD: 6551 cartridges ignore input while DCD is low (`-i "&C0"` or `-I`).
</details>

<details>
<summary><b>Callers connect but see garbage</b></summary>

Baud mismatch between `-s` and the BBS. Run the analyzer to detect the right rate.
</details>

<details>
<summary><b>The BBS hangs after an ungraceful disconnect</b></summary>

The watchdog (`-w 120`) pulses DTR after the timeout; press `H` in the dashboard for an
immediate hang-up. Three consecutive no-answers also trigger a pulse.
</details>

<details>
<summary><b>"tcpser: -s 12345 is not a supported serial speed" (or any exit code 2)</b></summary>

An option failed validation. The message says which one; `tcpser -h` lists valid values.
</details>

---

## Documentation

| | |
|---|---|
| [`docs/getting-started.md`](docs/getting-started.md) | **first call in 15 minutes**: cable, analyzer, call yourself, gate, dashboards, service (Pi and Mac) |
| [`docs/configuration.md`](docs/configuration.md) | the config file and every option, generated from the binary |
| [`docs/SECURITY_GUIDE.md`](docs/SECURITY_GUIDE.md) | threat model, gate, blocklist, dashboard exposure, deployment hardening |
| [`docs/security-setup.md`](docs/security-setup.md) | secure-install walkthrough and the `-E` hook sandbox |
| [`docs/AUDIT-2026-11-01.md`](docs/AUDIT-2026-11-01.md) | full security / stability / UX audit and the redesign roadmap (status at the top) |
| [`samples/`](samples/README.md) | systemd, launchd, nginx + TLS, fail2ban, firewall, installer, gate hooks |
| [`c64/`](c64/README.md) | the C64-side link analyzer |
| [`CHANGES`](CHANGES) · [`docs/SECURITY_CHANGELOG.md`](docs/SECURITY_CHANGELOG.md) | release notes |
| `man tcpser` | manual page |
| [`docs/README.md`](docs/README.md) | documentation index |

### Project structure

```
src/          C sources (bridge.c = connections/gate/blocklist/watchdog, modem_core.c = Hayes
              emulation, dashboard.c / webserver.c = dashboards, analyzer.c, secure_*.c …)
data/         PETSCII screens, blocklist template, systemd unit, launchd plist
docs/         guides, audit, images
samples/      deployment examples
c64/          6502 source and .prg/.d64 of the C64 link analyzer
man/          tcpser.1
```

### License

GPL-2.0 or later. See [`LICENSE`](LICENSE).

### Credits

- **Jim Brain** (brain@jbrain.com): original tcpser
- **Anthony Tolle** (atolle@gcns.com): ip232 support
- **David Jacoby** (david@unbreached.se): security hardening, dashboards, analyzer, BBS recovery, C64 optimizations
