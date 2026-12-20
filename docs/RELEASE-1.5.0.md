# TCPSER Scene Edition 1.5.0

20 December 2026 · [Change history](../CHANGES) · [Audit](REVIEW-2026-12-20.md)

## First launch

Every launch now checks the complete configuration before creating log
files or opening listeners. A configuration error prints the problem and
exits 2. Run the checks as the service account with the same environment
used by the service.

| Command | Behaviour |
| --- | --- |
| `tcpser` | Find and check the default config, then exit. Show help if none is found. |
| `tcpser check --config FILE` | Validate a specific file, print settings and exit. |
| `tcpser doctor --config FILE` | Also test local port availability and serial device access. Stop the service first. |
| `tcpser --config FILE` | Validate and start. Options following the file can override it. |

Default lookup uses `TCPSER_CONFIG` if set. Otherwise the first existing
`./tcpser.conf`, `/etc/tcpser/tcpser.conf` or `/usr/local/etc/tcpser/tcpser.conf`
wins. Explicit modem options never load a file implicitly. The service
examples rely on the built-in check and suppress restarts on exit 2.

To try the [local example](../samples/loopback.conf) from source, run
`make`, then `./tcpser --config samples/loopback.conf`. In the prebuilt
package use `./tcpser --config tcpser.conf`. Open
[the console](http://127.0.0.1:8080/) and connect VICE to ip232 port 25232.
The example keeps all ports on loopback. The normal caller default remains
`0.0.0.0:6400`.

## Before upgrading from 1.4.6

- Back up your BBS config, caller records, blocklist and customized screens.
  Reinstall now preserves operator files and provides updated templates as
  `.new`. Merge the changes you want before replacing a service unit.
- Fix invalid modem assignments, duplicate or overlapping listeners and
  malformed ip232 endpoints. Give explicit allowlist and blocklist paths as
  absolute names. Log, CSV and stats paths must be different.
- A remote console requires `TCPSER_DASH_TOKEN`. For remote use, keep the
  listener local and use the [TLS proxy sample](../samples/nginx/tcpser.conf).
  Web payloads require a token and loopback. `web-traffic = no` overrides the
  environment. Gate input bypasses traffic traces. Private content after
  the gate can still appear in diagnostics.
- The password gate accepts 1–63 printable ASCII characters. Use
  `password = env:TCPSER_GATE_PASSWORD`. Rotate credentials if older
  traces may contain them.

## Console and monitoring

Sign in again after upgrading. The browser now stores a random session
ID. F12 invalidates it on the server, including live feeds using that ID.
Sessions expire after eight hours or on restart. Scripts should send
`X-Tcpser-Token` directly. Older `?token=` URLs still work but can expose
credentials in logs. The former token-as-cookie method no longer works.

Set a separate `TCPSER_DASH_VIEW_TOKEN` to share the console in read-only
mode. Viewers can see IPs, events, metrics and traffic volumes. Session
content and operator actions are restricted to operators.

The [status screen](img/web-status.png) and [mobile layout](img/web-dashboard-mobile.png)
show each modem’s call phase, gate, port, direction and local connection.
A caller can be ringing while the emulator is offline. The session timer
starts when the BBS answers. Hangup confirmation tracks the selected
call through state changes and cancels if a different caller arrives.

Integrations using `/api/status` should recognize `gating`, `ringing` and
`dialing` alongside `idle` and `connected`. Read `lines[].gate` and
`lines[].ports` for multi-line setups. DCD reports the commanded signal
including inversion and forced carrier. Prometheus adds `tcpser_line_state`
and `tcpser_line_attached`. In CSV logs, `GATE_PASS` precedes ringing and
`CONNECTED` records an actual answer or successful outbound call.

## Reliability and remaining limits

Headless CSV and stats now preserve call order and byte totals across
restarts. On shutdown the main loop waits up to 1.8 seconds for bridges
to finish accounting before restoring ports and saving stats. A stalled
device can still hit that deadline. Busy screens run off the accept loop.
At eight occupied busy workers, additional callers receive a best-effort
short BUSY response.

The 28 integration tests cover the modem, console and new startup paths.
See [the test instructions](../README.md#quick-start) to repeat the checks.
The release was exercised on Apple silicon macOS with Chrome, pseudo-terminals
and VICE. Physical C64 hardware, a Linux service deployment, production TLS
and multi-day load remain to be verified.
