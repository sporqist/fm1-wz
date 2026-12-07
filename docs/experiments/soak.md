# Headset stress run

**No physical result yet.** The parser was tested using synthetic console captures. The [headphone telemetry](headphone-queues.md) can show a stall upstream of a receiver. A listener can still hear a gap after the radio accepts a packet.

Use a private directory under ignored `build/`. Keep one console log per instrument. The logger requires pyserial. Identify the two console ports first. Substitute their port names for PORT1 and PORT2 and run in separate terminals. The logger queries diagnostics over USB and does not select transport, role or route. Start the 30-minute listening interval after the first complete poll on both units. Allow an extra poll at the end. Use Ctrl+C to end each capture.

```sh
python tools/fm1_serial_log.py build/left.log --port PORT1 --period 5 --poll "status,dbg,phones,phones stats"
python tools/fm1_serial_log.py build/right.log --port PORT2 --period 5 --poll "status,dbg,phones,phones stats"
python tools/wz_soak.py build/left.log build/right.log
```

For the uninterrupted workload, keep both players in the same session with both headsets sending. Exercise browsing, performance gestures, editing, walking and turning. Note audible incidents and their elapsed times. Qualify deliberate link outages in a separate capture. Repeat with the host role swapped, and with the headsets swapped independently. Add single-headset and wired controls. Follow the [common recording method](skew.md) for timing.

Reports follow input file order. Durations count complete adjacent poll intervals. Disconnections, missing fields, reboot and intervals exceeding 1.5 times the chosen period interrupt coverage. The longest headset segment measures observed paired playback with no observed media restart or reset. Polls can miss short changes. Drop and queue increases across encoder resets are lower bounds. High-water values can include activity before logging. UI loops per second include static and skipped repaints. Use a camera to verify visible display updates and LED alignment.

Never publish raw logs, device addresses, recordings or projects. The aggregate JSON contains only selected counters, flags and elapsed intervals. Incomplete coverage, Digital Only violations, restarts, rising late counts, lost PCM or active input without packet progress require investigation. A clean report alone cannot satisfy the listening criterion.
