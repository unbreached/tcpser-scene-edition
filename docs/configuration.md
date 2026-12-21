# Configuration

Everything tcpser does is set by options. Each option has a short flag, a long
flag and a config-file key of the same name, so `-s 2400`, `--speed 2400` and
`speed = 2400` are the same thing. Values are validated at startup; a bad one
prints a message and exits with code 2.

- [The config file](#the-config-file)
- [Checking a configuration](#checking-a-configuration)
- [Precedence](#precedence)
- [Multi-line BBS](#multi-line-bbs)
- [Environment variables](#environment-variables)
- [All options](#all-options)

The option tables and the template on this page are generated from the binary
(`make docs`; `make check` fails when they drift).

## The config file

```
tcpser --config /etc/tcpser/tcpser.conf
```

One `key = value` per line. `#` starts a comment, values may be quoted, flags
take `yes`/`no`. Everything before the first `[line]` section is global; each
`[line]` is one modem and must contain `device = /dev/...` or `ip232 = PORT`.
Per-line settings (speed, init string, gate, screens, watchdog, session
limit and receive-only policy) carry over to the next `[line]` unless changed, exactly as the
command-line flags propagate to later `-d`/`-v`.

Use `receive-only = yes` on a line to refuse outbound dialing. To allow
dialing on a subsequent line set `receive-only = no` there. The optional
`web-screen = yes` is global and needs a loopback console and an operator
token. See [1.6.0](RELEASE-1.6.0.md) for what the preview can display.

`tcpser help config` prints this template:

<!-- template:begin -->
```ini
# tcpser configuration  (tcpser --config THIS_FILE; check with: tcpser check --config THIS_FILE)
#
# One `key = value` per line; keys are the long option names (tcpser -h).
# Flags take yes/no. Values may be quoted. `#` starts a comment.
# Everything before the first [line] section is global. Each [line] section
# is one modem and needs `device = /dev/...` or `ip232 = PORT`; settings in
# a [line] apply to that line and carry over to the next one unless changed.
# Put command-line overrides after --config FILE.
# Secrets: use `password = env:VAR` and the environment for web-token.

listen      = 6400
#listen-bind = 127.0.0.1  # local callers only
log-level   = 4
#log-file   = /var/log/tcpser/tcpser.log
#connlog    = /var/log/tcpser/connections.csv
#stats      = /var/lib/tcpser/stats
#maintenance-file = /usr/local/share/tcpser/maintenance.seq
#maintenance = yes  # start with incoming calls paused
#blocklist  = /var/lib/tcpser/tcpser.blocklist

# web console on localhost (put nginx + TLS in front to expose it)
#web        = 8080
#web-bind   = 127.0.0.1
#web-screen = yes  # private BBS output, requires TCPSER_DASH_TOKEN
#name       = My BBS

# notifications
#webhook    = https://discord.com/api/webhooks/...

[line]
device        = /dev/ttyUSB0
speed         = 2400
#init         = &C0&K3
#receive-only = yes  # reject all outbound ATD commands
backspace-gate = yes
#password     = env:TCPSER_GATE_PASSWORD
gate-timeout  = 20
gate-fails    = 3
#banner       = /usr/local/share/tcpser/prelogin.seq
#granted      = /usr/local/share/tcpser/accessgranted.seq
watchdog      = 120
#max-session  = 120

# a second line, e.g. VICE over ip232 (inherits the gate settings above)
#[line]
#ip232        = 25232
#speed        = 38400
```
<!-- template:end -->

## Checking a configuration

All launches run preflight once, before log files, serial devices and
listeners open. An invalid setting exits with status 2. Run `tcpser`
with no arguments for a check-only preview. `tcpser check` and
`tcpser doctor` use the same search when no options are given.

1. If `TCPSER_CONFIG` names a file, use it. A missing file is an error.
2. Otherwise try `./tcpser.conf`, `/etc/tcpser/tcpser.conf` and
   `/usr/local/etc/tcpser/tcpser.conf` in that order. The first existing
   file wins. An invalid file stops the search.
3. With no file, `tcpser` displays help. Explicit `check` and `doctor`
   return status 2.

Explicit modem flags and `--config FILE` never load a second config
implicitly. Place overrides after the file. The summary lists every
file used and the effective routes.

```
tcpser check --config /etc/tcpser/tcpser.conf
tcpser check -d /dev/ttyUSB0 -s 2400 -p 6400 -x
```

`check` validates options and prints resolved addresses, routes, speeds
and gate modes. The Traffic line tells you whether the web console can
show session content. Use `web-traffic = no` or `--no-web-traffic` to
disable it even if `TCPSER_DASH_TRAFFIC` is set. Preflight checks paths
and detects configured caller, ip232 and console address/port overlaps
without creating files or binding sockets.

For an additional local check, stop the service and run
`tcpser doctor --config FILE` as the service user. It binds and releases
each address without listening, then checks character-device type and
read/write access without opening the serial device. It exits 1 for an
unavailable resource, 2 for invalid configuration or 0 for success.
The check cannot guarantee future availability or verify wiring.
Option errors exit with code 2. Config syntax errors include the line number.

Only an omitted modem list means all lines. Empty lists, invalid indices
and duplicate caller ports fail startup. Use `listen-bind = 127.0.0.1`
to keep callers local. This setting is independent of `ip232-bind` and
`web-bind`. Explicit blocklist and allowlist paths must be absolute.

## Precedence

Config files expand in place. Put overrides **after** `--config FILE`.
Later single-value options take precedence. Repeatable settings such as
`listen` and `webhook` accumulate. Environment variables supply defaults
for settings that have one, followed by built-in defaults.

Secrets should not be in the file or on the command line: use
`password = env:VARNAME` and set the web token through `TCPSER_DASH_TOKEN`
(systemd: `EnvironmentFile=`).

## Multi-line BBS

Each `-d`/`-v` (or `[line]`) starts a new line, numbered from 0. Callers are
routed to the first idle line of the port they called. `-p PORT:MODEMS`
restricts a port to specific lines:

```ini
listen = 23:0,1      # port 23 rings lines 0 and 1
listen = 64128:2     # port 64128 rings line 2 only

[line]
device = /dev/ttyUSB0
speed  = 2400
[line]
device = /dev/ttyUSB1
speed  = 2400
[line]
ip232  = 25232
speed  = 38400
```

## Environment variables

| Variable | Option | Effect | Default |
|----------|--------|--------|---------|
| `TCPSER_BLOCKLIST` | `--blocklist` | persistent IP blocklist file | `tcpser.blocklist` in the working directory |
| `TCPSER_ALLOWLIST` | `--allowlist` | IPs never blocked or rate limited | `tcpser.allowlist` in the working directory |
| `TCPSER_LISTEN_BIND` | `--listen-bind` | all caller ports | `0.0.0.0` |
| `TCPSER_DASH_BIND` | `--web-bind` | web console bind address | `127.0.0.1` |
| `TCPSER_DASH_TOKEN` | `--web-token` | require sign-in on the console and authenticate the API | none |
| `TCPSER_DASH_HOST` | `--web-host` | host names accepted in `Host` when no token is set | IP addresses and `localhost` only |
| `TCPSER_DASH_TRAFFIC` | `--web-traffic` | `1` = payload bytes in the traffic feed | off |
| `TCPSER_DASH_NAME` | `--name` | BBS name in the web console | `TCPSER` |
| `TCPSER_IP232_BIND` | `--ip232-bind` | bind address of the `-v` listener | `127.0.0.1` |
| `TCPSER_TUI_PHOSPHOR` | `--phosphor` | terminal dashboard palette (`color`, `green`, `amber`, `white`) | `color` |
| `TCPSER_TUI_ASCII` | `--ascii` | ASCII glyphs in the terminal dashboard | off |
| `NO_COLOR` | | monochrome terminal dashboard | |
| `TCPSER_PEER_IP` | | set *by* tcpser for the `-E` hook: the caller's IP | |

## All options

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
