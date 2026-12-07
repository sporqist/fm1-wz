# MIDI in Shared and Split sessions

Connect a MIDI controller to the **host** over USB or TRS. Both players can still use the panel for session control. The guest receives the accepted performance through the session link. These headphone builds reserve Bluetooth for their existing radio roles and cannot add a Bluetooth MIDI controller.

| Input | Session behavior |
|---|---|
| Host notes in NOTE, SEL or TRACK routing | Play and record only tracks the host owns. NOTE routing checks each matching track separately. A blocked track leaves its pattern and voice untouched. Held sample releases still pass through after an ownership change. |
| Host learned parameter CC | Use the host's timed control queue while playing. Stopped edits take effect immediately and send their mirror. A CC remains a base parameter edit, including beneath a lock or motion. It does not create a recorded sweep. |
| Host learned Play, Record and Previous/Next | Follow the host panel action where that action is available. The chosen host clock still handles external realtime messages. |
| Guest channel messages | No direct session edits or private notes. **MIDI USE HOST** identifies the supported connection. Clear queued learned buttons and stale raw guest input when changing guest roles. |
| Learned PERFORM effect buttons and macros | **MIDI FX BLOCKED** during shared play and while stopped in a session. They lack a shared hold identity and macro protocol. The mapping remains saved. |
| Solo and Time Sync | Keep local notes, controls and recording on each instrument. Time Sync continues to follow its selected clock. |

**MIDI PEER TRACK** means the target belongs to the other player. **MIDI QUEUE FULL** means the event was refused before recording or changing its parameter. Messages use the existing temporary display and can coalesce. They never wait for drawing inside the audio interrupt.

**STOP FOR SAMPLE** protects direct sample and layer changes while playing or starting. A raw selector cannot prove the other player has a new user bank. Factory banks remain selectable. A previously muted user layer needs a stopped change before it can become audible. Leave both devices stopped while missing assets transfer. The helper checks the resting patch beneath automation and a pending switch to the sample engine. Foreground callers must mask the audio interrupt while reading its live queue. The helper cannot independently establish remote sample identity.

## Regression

[The host test](../../tests/wz_session_midi.c) injects source-tagged messages into the real MIDI ring and exercises the ownership and live queues. It checks both Split layouts, shared tracks, transitions into and out of a guest session, armed notes, learned controls, denied direct sample changes, stopped mirrors, queue overflow, local operation and Time Sync. These are software tests. They do not measure cable latency, physical controller response or receiver acoustics.

```sh
python3 tools/build.py --gen-only
for wifi in 0 1; do
    cc -O1 -Wno-int-to-pointer-cast -Ibuild/gen -Ifirmware/src -Ifirmware/hal \
        -DWZ_WIFI_SESSION=$wifi tests/wz_session_midi.c -lm -o build/session-midi-$wifi
    build/session-midi-$wifi
done
```
