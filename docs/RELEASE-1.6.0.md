# TCPSER Scene Edition 1.6.0

## Try the console

Run `./tcpser demo` and open [the loopback console](http://127.0.0.1:8080/).
Choose **5 Monitor** to see the current BBS call on a single modem.
**F3 Callers** shows previous calls and aggregate statistics.
Use `./tcpser demo -H 8181` to choose another port. Ctrl-C stops the demo.
It ignores service configuration, opens no caller or ip232 sockets, runs no
hooks and exposes no live API.

### Leave a dashboard on screen

Press **6** or open [the dashboard](http://127.0.0.1:8080/dashboard).
The demo shows one caller at a time. At hangup the display switches to
the last call summary. The next caller passes the gate and rings before
the session timer starts over. Live installations with multiple modems
still show all configured lines.
In live use the display follows the existing console sign-in policy.
Choose a viewer session on shared machines. Session expiry still applies.

**F** enters full screen or fills the browser window. The display requests
a screen wake lock where available. Move the mouse or press a key to show
the controls again. **←** and **→** switch views. **Pause** freezes panel
rotation while data continues to update. The interval selector offers 10,
15, 30 and 60 seconds.

The display uses `GET /api/dashboard`. It receives aggregates, recent
call outcomes, fixed modem transitions and traffic counts by second. It
excludes IP addresses, device paths, free-form log messages and screen or
traffic content, including for operators.

![Dashboard in the demo](img/web-wall.png)

### Inspect one line

![Demo line monitor](img/web-monitor.png)

## Upgrade from 1.5.0

Existing configurations keep working. Plain `./tcpser` still checks the
default configuration and exits. Starting with `--config FILE` or explicit
modem options still validates the settings before opening listeners.

- Add `receive-only = yes` under `[line]` or use `--receive-only` to reject
  outbound ATD, phonebook and redial commands with ERROR. Incoming calls
  still work. ATZ and AT&F preserve this policy. The next line inherits it
  unless you set `receive-only = no` or `--allow-dial`. Preflight rejects
  a conflicting outbound `--direct`. The setting affects modem calls only.
- Leave `web-screen` off unless the operator needs to see session content.
  To enable it, set `TCPSER_DASH_TOKEN` in the service environment, use
  `web = 8080` on loopback and add `web-screen = yes` before the first
  `[line]`. It works independently of `web-traffic`.
- Run `./tcpser check --config FILE` to review line policies and
  `./tcpser doctor --config FILE` to probe local resources before starting.

## What the monitor measures

Each line keeps 12 recent transitions in memory. Durations use a monotonic
clock. Setup time runs from ringing to carrier for inbound calls, or from
dialing to carrier for outbound calls. Gate time appears separately. A
direct inbound call skips ringing and has no ring-to-answer time.
Session endings distinguish a remote hangup, a local hangup, DTR loss,
a session limit, an operator hangup and other causes.

The screen approximates a 40×25 terminal from BBS output during an answered
incoming call. It handles [PETSCII controls](https://www.c64-wiki.com/wiki/PETSCII)
for cursor movement, home, clear, insert, delete, scrolling, case, reverse
video and 16 colours. Graphics use approximate Unicode glyphs. Custom
character sets, local video memory and binary transfers cannot be reproduced
faithfully. Echoed keystrokes, passwords and private messages may be visible.
Incoming keystrokes and pre-connect gate exchanges do not feed the renderer.

The operator console requests a frame only while Monitor is visible. The
server clears the frame at hangup. `GET /api/screen/N` returns HTTP 204
without an active incoming session, 403 to viewers or when disabled, and
404 for unknown lines when authorized. Each frame has `call_id`, zero-based
`x` and `y`, `lower`, and two base64 arrays of 1,000 bytes in row order.
`text` holds PETSCII and `attr` holds the colour index with bit 4 for reverse.
Frames are excluded from `/api/status`, SSE and the saved stats file.

## Caller statistics

F3 and `analytics` in `/api/status` summarize up to 256 completed inbound
calls since startup. Each returning address has at least two such calls.
Shared addresses and changing IPs make this an estimate of repeat activity.
The hourly chart groups call starts by server-local hour. Average and
longest duration are in whole seconds. This window is memory-only and
separate from the existing recent history and lifetime counters.

## Download and verify

The build workflow assembles source, Linux x86-64, Linux AArch64 (including
64-bit Raspberry Pi OS), macOS arm64 and macOS x86-64 archives. Choose the
archive matching `uname -m`. Use the source build for 32-bit Raspberry Pi OS.
The macOS binaries are unsigned. The binary archives include a loopback
`tcpser.conf`. Check the matching line in `SHA256SUMS` against the downloaded
archive with `shasum -a 256 FILE` or `sha256sum FILE` before unpacking it.

Branch builds produce temporary GitHub Actions artifacts. Pushing a matching
version tag such as `v1.6.0` publishes a GitHub release only after the build,
test and archive verification jobs pass.
