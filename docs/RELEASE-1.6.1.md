# TCPSER Scene Edition 1.6.1

## Leave the BBS on display

Run `./tcpser demo` and open the [dashboard](http://127.0.0.1:8080/dashboard).
The demo uses sample calls on a single modem. Press **F** to fill the screen.
Use **Daily** to compare busy signals and answered calls over 7, 30 or 90 days.
Hover over a date to see its counts and utilization. **Pause** holds the
current panels while the numbers continue to update.

![Daily activity and station records](img/web-daily.png)

Choose **Idle screen** or press **I** to preview the 12-second loop.
On a phone, the button sits below the station name. **Display** opens the
idle delay and sound controls. The idle screen uses your `--name`,
the listening port and the modem speed. It rotates between the station name,
records and pixel art. It never uses the contents of a caller's screen.

The artwork uses 40 columns and 25 rows in landscape. On a tall phone
screen it switches to 24 columns and 40 rows to keep the type legible.

<p>
  <img src="img/web-idle.png" alt="The demo station's floppy disk in the landscape preview" width="70%">
  <img src="img/web-idle-portrait.png" alt="Portrait preview with the station name, port and modem speed" width="18%">
</p>

- The idle screen starts after 30 seconds with all modems attached and idle,
  or after 3 seconds in the demo. You can change the delay or turn it off.
  Reduced-motion mode starts with automatic rotation and the idle screen off.
- Move the pointer, tap or press a key to return. An incoming call, a modem
  going offline, maintenance or a lost dashboard connection also brings
  back the live view on the next update. Live polling runs every two seconds.
- **Modem sounds** plays a test ring when you enable it. Ring, connect and
  hangup tones are synthesized locally. Reloading the tab silences them.
- Use a viewer account for a shared display. Anyone with access to the
  browser can open the console with the same account.

## How to read the numbers

| Display | What it counts |
| --- | --- |
| Calls 24h | Connections accepted for processing in the current and previous 23 hourly buckets. Some callers never reach carrier. |
| Answered | Incoming calls that reached carrier, counted on the server's local date at answer. |
| Busy | Attempts accepted by the busy handler when no modem on the requested port was available. Repeated attempts count separately. Maintenance replies are excluded. |
| Line use today | Connected seconds, including outbound calls, divided by configured line seconds while tcpser was running. A call crossing midnight contributes to both dates. |
| Last call | Time since the last incoming call ended, its duration and combined bytes in both directions. Visible between calls on a single modem. |
| Longest call | Longest completed incoming session. |
| Busiest day | Highest answered count on a local calendar date. Ties keep the earlier date. |
| Peak in 24h | Most incoming answers in a rolling window of 1,440 one-minute buckets. This can span two dates. |

Add `stats = /var/lib/tcpser/stats` before the first `[line]`, or pass
`-Y FILE`, to keep the new counters across restarts. Choose a writable
location. The file is saved every 60 seconds and on graceful shutdown.
It still includes recent caller IP addresses. The new daily totals and last
call summary contain no addresses. Without a stats file, the records start
over when the process restarts.

Existing configurations and stats files work as before. Older files lack
the new records, so these start at zero on upgrade. The daily chart covers
90 local dates including today. Records can outlive that window. The
**Callers** panel still describes the latest 256 inbound sessions in memory.

## Pause calls for maintenance

In the live console choose **F6 Security → Pause calls** and confirm. New
incoming callers on all ports get a short maintenance message. Existing
calls continue. Choose **Resume calls** to reopen the board. The dashboard
shows maintenance status and has no controls for changing it.

In the terminal dashboard (`-M`) press **M** and confirm with **Y** to
pause calls, and the same again to resume. The session banner reads PAUSED
while no call is up.

To customize the message, point to a readable text or PETSCII file. For
example, place these settings before the first `[line]` in your config.

```ini
maintenance-file = /usr/local/share/tcpser/maintenance.seq
busy-hold = 8
#maintenance = yes
```

The file is sent as raw bytes. The same hold time applies to busy and
maintenance screens. Setting the file alone leaves calls enabled. Uncomment
`maintenance = yes` or pass `--maintenance` to start paused. Console changes
last until restart and leave the configuration file unchanged.

Check the configuration with `./tcpser check --config FILE`. To automate
the same operator action, use `POST /api/maintenance/on` or
`POST /api/maintenance/off` with the existing console authentication and
`X-Requested-With: tcpser` header. The viewer and demo cannot change the mode.
