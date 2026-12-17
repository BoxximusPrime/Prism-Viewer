# Second Life WebRTC voice: protocol and client specification

Derived from reading Linden Lab's viewer (`secondlife/viewer`, branch `develop`, fetched 2026-11-15) for protocol knowledge only. Everything below is a description in our own words; short JSON/LLSD shapes and API signatures are given where the exact form matters. No Linden code is to be copied.

| File | What it covers |
|---|---|
| `indra/newview/llvoicewebrtc.cpp` (3892 lines) / `.h` (801) | Viewer-side protocol: sessions, connections, provisioning, ICE trickle, data channel, positions |
| `indra/llwebrtc/llwebrtc.cpp` (2336) / `llwebrtc.h` / `llwebrtc_impl.h` | libwebrtc usage: threads, factory, ADM wrapper, APM, peer connection, SDP munging |
| `indra/newview/llvoiceclient.cpp` | Module selection by `VoiceServerType`, event-queue handlers `ParcelVoiceInfo`, `RequiredVoiceVersion` |
| `indra/newview/llviewerregion.cpp` | Seed capability names, `isVoiceEnabled`, `isRegionWebRTCEnabled` |
| `indra/newview/llvoicechannel.cpp` | Group/ad-hoc/P2P channel credentials via `ChatSessionRequest` |
| `indra/newview/llnearbyvoicemoderation.cpp` | `SpatialVoiceModerationRequest` |
| `indra/newview/llagent.cpp` | Teleport hide/unhide hooks |
| `indra/llinventory/llparcelflags.h`, `indra/llmessage/llregionflags.h` | Voice flag bit values |
| `indra/newview/app_settings/settings.xml` | Defaults of the voice settings |

libwebrtc API signatures were checked against Linden's m144 headers at `...\scratchpad\webrtc_pkg\include\webrtc`.

Line numbers are approximate (±5) and refer to the files above.

---

## 0. Big picture

* There is no SIP and no separate voice daemon. Every voice "connection" is one libwebrtc `PeerConnection` from the viewer to a Linden voice server (a Janus-based "Secondlife WebRTC Gateway"; `llvoicewebrtc.cpp:104`, `:478`).
* Signaling does **not** go to the voice server directly. The viewer POSTs its SDP offer to a **region capability** (`ProvisionVoiceAccountRequest`), the simulator relays it to the voice server, and the SDP answer comes back in the HTTP response. ICE candidates are trickled through a second region capability (`VoiceSignalingRequest`). Teardown is a POST with `logout: true` to the provisioning cap.
* After media is up, all control traffic (join, position, per-peer mute and gain) and all server-to-viewer events (join, leave, power, VAD, moderator mute, server version) travel as **JSON text over one WebRTC data channel** labelled `SLData`.
* Spatial ("nearby") voice uses **one connection per nearby region** (agent region plus neighbours within 100 m of the avatar), all in one logical session called `"Estate"`. Only the connection to the agent's current region is "primary" and carries the microphone; the others are receive-only.
* Private parcel voice uses a single connection to the agent's region, with `parcel_local_id` in the provisioning body.
* Group, conference and P2P calls ("ad-hoc") use `channel_type: "multiagent"` plus a channel ID and credentials obtained from `ChatSessionRequest`.

---

## 1. Capabilities, HTTP bodies, error and retry behaviour

### 1.1 Capability names

The viewer requests these in the seed capability request (`llviewerregion.cpp:3318-3340`):

| Capability | Used for | Used by WebRTC path? |
|---|---|---|
| `ProvisionVoiceAccountRequest` | Offer/answer exchange (connect) and `logout` (disconnect) | Yes (`llvoicewebrtc.cpp:2964, 3027, 3837`) |
| `VoiceSignalingRequest` | Trickled ICE candidates and the "completed" marker | Yes (`llvoicewebrtc.cpp:2730`) |
| `SpatialVoiceModerationRequest` | Estate-manager mute/unmute of nearby speakers | Yes (`llnearbyvoicemoderation.cpp:73`) |
| `ChatSessionRequest` | Getting channel credentials for group/ad-hoc/P2P calls (method `call`) | Indirectly (`llvoicechannel.cpp:489, 623`) |
| `ParcelVoiceInfoRequest` | Legacy Vivox parcel channel lookup | Requested in seed, **never called** by the WebRTC code |

**Each connection uses the caps of its own region.** A connection to a neighbouring region looks up that region object by UUID and calls `getCapability` on it (`llvoicewebrtc.cpp:2722, 2955, 3014`). So a client must hold seed capabilities for child (neighbour) regions too, not only the root region. If the region is unknown or its caps have not arrived, provisioning simply retries on the next 100 ms tick (`:3017-3024`).

### 1.2 Transport details common to all three requests

* HTTP **POST**, LLSD body. The viewer uses its standard `HttpCoroutineAdapter::postAndSuspend`, which serializes to LLSD+XML (`Content-Type: application/llsd+xml`) and parses an LLSD response. No custom headers are set; `setWantHeaders(true)` only asks the library to keep the response headers (`:2769, :2986, :3055, :3864`).
* No explicit timeout or retry count is set, so the llcorehttp defaults apply. (From memory of llcorehttp, not re-verified in this pass: a 30 s request timeout and a small automatic retry count for transport/5xx errors.)
* Requests are made from the main thread's coroutines. Each in-flight request increments `mOutstandingRequests`; a connection object is only destroyed once that count is back to zero (`:3346-3352`).

### 1.3 Provisioning (connect): spatial (estate or parcel)

When: once the local SDP offer exists (state `REQUEST_CONNECTION`, see §2.5). Function `LLVoiceWebRTCSpatialConnection::requestVoiceConnection` (`llvoicewebrtc.cpp:3005-3083`).

Request body (LLSD map):

```
{
  "jsep": { "type": "offer", "sdp": "<munged local offer SDP, see §4.7>" },
  "parcel_local_id": <S32>,          // only for a private parcel channel; omitted for estate voice
  "channel_type": "local",           // both estate and parcel
  "voice_server_type": "webrtc"
}
```

* `parcel_local_id` is present only when the connection was created with a valid parcel local ID (`!= -1`, `INVALID_PARCEL_ID`), i.e. for a private-parcel session (`:3043-3046`). Estate connections (agent region and neighbours) omit it.
* The viewer-internal parcel channel string `"<regionUUID>-<parcelLocalID>"` and the estate channel name `"Estate"` are **never sent** to the server; they are only map keys inside the viewer (`:737`, `:2472`).

### 1.4 Provisioning (connect): ad-hoc / group / P2P

`LLVoiceWebRTCAdHocConnection::requestVoiceConnection` (`llvoicewebrtc.cpp:3815-3891`), POSTed to the agent region's `ProvisionVoiceAccountRequest` (the connection is created with the agent's region ID, `:2495-2497`):

```
{
  "jsep": { "type": "offer", "sdp": "<munged offer>" },
  "credentials": "<channel_credentials string>",
  "channel": "<channel_uri string>",
  "channel_type": "multiagent",
  "voice_server_type": "webrtc"
}
```

`channel` and `credentials` come from `voice_credentials.channel_uri` / `voice_credentials.channel_credentials` in the `ChatSessionRequest` response (`llvoicewebrtc.cpp:1584-1585`; `llvoicechannel.cpp:666`). The `ChatSessionRequest` body the viewer sends for a call is:

```
{ "method": "call", "session-id": <UUID>,
  "alt_params": { "preferred_voice_server_type": "webrtc" } }
```

(`llvoicechannel.cpp:622-634`; preferred type comes from the `VoiceServerType` setting, else the current module's type.) A 403 there means "voice not allowed".

### 1.5 Provisioning response (both kinds)

`OnVoiceConnectionRequestSuccess` (`llvoicewebrtc.cpp:3085-3114`). On HTTP success the body must contain:

```
{
  "jsep": { "type": "answer", "sdp": "<remote answer SDP>" },
  "viewer_session": <UUID>
}
```

* All of `viewer_session`, `jsep`, `jsep.type == "answer"` and `jsep.sdp` must be present, otherwise the viewer logs "Invalid voice provision request result" and goes to `SESSION_EXIT` (closes and starts over) (`:3095-3109`).
* `viewer_session` is stored as a UUID (`mViewerSession` is an `LLUUID`, `llvoicewebrtc.h:735`) and echoed back in every later ICE and logout request for this connection.
* The answer SDP is applied as-is with `SetRemoteDescription(kAnswer)` (no munging of the answer) (`llwebrtc.cpp:1680-1696`).

HTTP error mapping (`:3068-3080`, `:3873-3885`): 409 Conflict → "channel full"; 401 Unauthorized → "channel locked"; anything else → unknown error. In all error cases the connection goes straight to `SESSION_EXIT` (close the peer connection) **without** sending a logout, and then, unless it was being shut down, restarts from scratch (§1.8).

### 1.6 ICE candidate trickle

`processIceUpdates` / `processIceUpdatesCoro` (`llvoicewebrtc.cpp:2691-2789`), POSTed to the connection region's `VoiceSignalingRequest`.

Gating:
* libwebrtc callbacks for candidates and gathering state are **withheld until the answer has been applied** (`mAnswerReceived`). Candidates produced before that are cached inside the library and released all at once after `SetRemoteDescription` succeeds, followed by a re-report of the current gathering state (`llwebrtc.cpp:1859-1865, 1998-2018, 2096-2114`). So the first trickle request always comes after the provisioning response, and therefore after `viewer_session` is known.
* The check runs on every 100 ms tick of the connection state machine, in any state, while the connection is not shutting down (`llvoicewebrtc.cpp:3144-3147`). A request is launched only if there are queued candidates or the "gathering complete" flag is set.

Body when candidates are queued (all queued candidates in one array; the queue is then cleared):

```
{
  "candidates": [
    { "sdpMid": "0", "sdpMLineIndex": 0, "candidate": "<trickle string>" },
    ...
  ],
  "viewer_session": <UUID>,
  "voice_server_type": "webrtc"
}
```

Body for end-of-candidates, sent only on a tick when no candidates are queued and gathering has completed (the flag is cleared after sending):

```
{
  "candidate": { "completed": true },
  "viewer_session": <UUID>,
  "voice_server_type": "webrtc"
}
```

Note the key change: plural `candidates` (array) for real candidates, singular `candidate` (map) for the completed marker (`:2738-2758`).

Candidate string format (built by hand in `iceCandidateToTrickleString`, `llwebrtc.cpp:1943-1986`) - this is **not** libwebrtc's `ToString()` output and has **no** `candidate:` prefix and none of the `generation`/`ufrag`/`network-id`/`network-cost` extensions:

```
<foundation> <component> <protocol> <priority> <ip> <port> typ host
<foundation> <component> <protocol> <priority> <ip> <port> typ srflx raddr <ip> rport <port>
<foundation> <component> <protocol> <priority> <ip> <port> typ relay raddr <ip> rport <port>
<foundation> <component> <protocol> <priority> <ip> <port> typ prflx raddr <ip> rport <port>
... plus " tcptype <active|passive|so>" appended when protocol is "tcp"
```

`sdpMid` and `sdpMLineIndex` are the candidate's own values (`sdp_mid()`, `sdp_mline_index()`); with BUNDLE these are normally `"0"` / `0`.

Batching and rate: at most one new request per 100 ms tick per connection; there is no guard against a second request starting while one is in flight. The "gathering NEW" state resets the completed flag (`llvoicewebrtc.cpp:2675-2678`).

Errors: any non-success HTTP status puts the connection in `SESSION_RETRY` (back off, then full reconnect; §1.8) (`:2782-2786`). A missing cap or missing region silently skips that tick.

### 1.7 Disconnect ("logout")

`breakVoiceConnectionCoro` (`llvoicewebrtc.cpp:2944-2999`). POST to the connection region's `ProvisionVoiceAccountRequest`:

```
{ "logout": true, "viewer_session": <UUID>, "voice_server_type": "webrtc" }
```

* Sent when a connection that reached at least `CONNECTION_WAIT` is shut down normally, and after the retry back-off of a failed connection (§1.8). Before sending, the viewer detaches its data-channel observer and forgets the audio/data interfaces.
* The response is ignored (success or failure). Only after it returns does the viewer close the peer connection (`SESSION_EXIT` → `shutdownConnection`). Comment at `:2988`: the logout is a "courtesy"; dropping the WebRTC connection also ends the session on the server.
* During application exit the logout POST is skipped entirely; the peer connections are just closed (`:3304-3319`).
* There is **no** "leave" message on the data channel.

### 1.8 Connection state machine, retry and back-off

Per-connection states (`llvoicewebrtc.h:682-699`), driven every 100 ms on the main thread (`llvoicewebrtc.cpp:3140-3364`):

| State | Action |
|---|---|
| `START_SESSION` | Clear ICE-complete flag; call `initializeConnection(iceServers)` (async: creates PeerConnection, data channel, track, then `CreateOffer`). Go to `WAIT_FOR_SESSION_START`. |
| `WAIT_FOR_SESSION_START` | Wait for `OnOfferAvailable` (sets `REQUEST_CONNECTION`). |
| `REQUEST_CONNECTION` | Launch provisioning POST; go to `CONNECTION_WAIT`. |
| `CONNECTION_WAIT` | Wait for the PeerConnection to reach `kConnected` (`OnAudioEstablished` → `SESSION_ESTABLISHED`). |
| `SESSION_ESTABLISHED` | Spatial: set `primary=false` for now. Apply receive volume. Notify "established". Go to `WAIT_FOR_DATA_CHANNEL`. |
| `WAIT_FOR_DATA_CHANNEL` | When the data channel is open: send join (§3.2), go to `SESSION_UP`; spatial: compute and force-send position; non-spatial: apply mic mute. |
| `SESSION_UP` | Reset back-off. Spatial: recompute primary (region == agent region); if it changed, set track mute to `muted || !primary` and resend join. Every 2 s request stats. |
| `SESSION_RETRY` | Wait the back-off, then report failure and go to `DISCONNECT`. |
| `DISCONNECT` | Send logout (§1.7) unless app is exiting; go to `WAIT_FOR_EXIT`. |
| `SESSION_EXIT` | `shutdownConnection()` (closes PC); go to `WAIT_FOR_CLOSE`. |
| `WAIT_FOR_CLOSE` | Wait for `OnPeerConnectionClosed` → `CLOSED`. |
| `CLOSED` | If not shut down: go back to `START_SESSION` (full reconnect, new offer). If shut down and no requests outstanding: delete the connection. |

Any state above sees `mShutDown` and diverts to `DISCONNECT` (if provisioning has been attempted) or `SESSION_EXIT` (if not). Once in a stopping state (`SESSION_RETRY` and later, mask `0x1F80`) ordinary state changes are ignored (`llvoicewebrtc.h:704-720`).

Back-off (`llvoicewebrtc.cpp:2614, 3286-3302`): initial wait is a random 0.5-1.5 s; each retry adds another random 0.5-1.5 s until it reaches 10 s (`MAX_RETRY_WAIT_SECONDS`). Reset to a fresh random 0.5-1.5 s each tick in `SESSION_UP`.

What triggers `SESSION_RETRY`:
* ICE trickle POST failure (`:2785`).
* `OnRenegotiationNeeded` from the library (`:2859-2867`), raised on: PeerConnection creation failure, `CreateOffer` failure, `SetRemoteDescription` failure, `PeerConnectionState::kFailed`, or `kDisconnected` that lasts 10 s (`llwebrtc.cpp:1573-1578, 1868-1932, 2070-2095`).
* Missing provisioning cap (`llvoicewebrtc.cpp:3028-3033`).

Note: a provisioning HTTP error (or a bad answer body) does **not** go through `SESSION_RETRY`; it goes directly to `SESSION_EXIT` and then immediately restarts, so there is no back-off for repeated provisioning failures beyond the few 100 ms ticks the state machine takes.

There is no overall connect timeout. A connection stuck in `CONNECTION_WAIT` (e.g. ICE never succeeds) only leaves when libwebrtc reports `kFailed` (its own ICE timeout, typically ~30 s) or the connection is shut down.

---

## 2. Which connections exist and when

### 2.1 Module selection (`llvoiceclient.cpp:186-255, 532-550`)

* On region change and when simulator features arrive, the viewer reads `VoiceServerType` from the **SimulatorFeatures** cap response. Empty is treated as `"webrtc"` for the agent region. If the type differs from the current module, spatial channel processing is stopped; if WebRTC, `processChannels(true)` is called.
* For **neighbour** connections the check is strict: a region is only connected if its simulator features contain `VoiceServerType == "webrtc"` exactly (`llvoicewebrtc.cpp:2381-2405, 2445-2460`). This strict check is also applied each tick to every existing estate connection, including the agent region's (`:2431-2437`), so in practice a region must advertise `"webrtc"` or its estate connection is torn down.
* Event-queue message `RequiredVoiceVersion` (body: `voice_server_type`, `major_version`) only warns the user if `major_version` > 2; the WebRTC module reports major version 2, minor 0 (`llvoicewebrtc.cpp:246-247`; `llvoiceclient.cpp:964-1011`).

### 2.2 Deciding estate vs parcel vs no voice (every 100 ms, `voiceConnectionCoro`, `llvoicewebrtc.cpp:670-797`)

Only while not in a non-spatial (ad-hoc) call and while channels are being processed:

1. If the user has voice disabled → leave all channels.
2. If the agent region's region flags lack `REGION_FLAGS_ALLOW_VOICE` (bit 28 of the 64-bit region flags; `llregionflags.h:87`, `llviewerregion.cpp:863-866`) → voice off (leave channels, release PTT).
3. Look at the agent's current parcel (from `ParcelProperties`, as long as its local ID is not -1):
   * `PF_ALLOW_VOICE_CHAT` (bit 29, `1<<29`) clear → voice off.
   * else `PF_USE_ESTATE_VOICE_CHAN` (bit 30, `1<<30`) clear → **private parcel channel**: if not already in or joining channel `"<regionUUID>-<parcelLocalID>"`, start a parcel session (`:733-744`).
   * else → estate voice.
4. If estate voice is wanted and not already in/joining the estate session → start the estate session (`:746-750`).
5. If voice is on, update positions (§5), which also recomputes the neighbour set.
6. Then, on the voice work queue: run every session's connection state machines; if channels are processed, voice is enabled and the agent is not hidden, send a position update if dirty and refresh own speaking level.

`ParcelVoiceInfo` event-queue message (`llvoiceclient.cpp:1014-1047, 1208-1210`; body `region_name`, `parcel_local_id`, `voice_credentials { channel_uri, channel_credentials }`): the WebRTC module uses it only to overwrite the cached flags (`llvoicewebrtc.cpp:1612-1638`):
* `channel_uri` empty → clear `PF_ALLOW_VOICE_CHAT` on the agent parcel (or clear `REGION_FLAGS_ALLOW_VOICE` if there is no parcel).
* `PF_USE_ESTATE_VOICE_CHAN` := (`channel_uri` parsed as a UUID equals the agent region's UUID).
The decision loop in step 3 then picks this up on the next tick. The credentials themselves are not used.

### 2.3 Estate session: agent region + neighbours

* Session key `"Estate"`; first connection created for the agent's region at session creation (`llvoicewebrtc.cpp:2468-2476`).
* Neighbour set, recomputed every tick inside `updatePosition` (`:801-830`): the agent's current region, plus whichever regions contain the 8 points at **100 m** (2 × `MAX_AUDIO_DIST` of 50 m) from the avatar's voice position in the 8 compass directions (N, NE, E, SE, S, SW, W, NW; the diagonals use (±0.707, ±0.707)). Only regions the viewer knows about (connected child regions with non-null IDs) count. No hysteresis. With 256 m regions this yields 1-4 regions; the code comments allow for up to nine.
* Each tick (`estateSessionState::processConnectionStates`, `:2410-2464`): connections whose region left the set, or whose region no longer advertises `VoiceServerType == "webrtc"`, are shut down; a new connection is created for every region in the set that has none (and passes the WebRTC check). New connections inherit the session's mic-mute and speaker volume.
* **Primary**: the connection whose region ID equals the agent's current region ID (`:3262-3274`). Recomputed every tick while `SESSION_UP`; a change re-sends the join message with or without `"p": true` and re-applies mic mute.
* **Mic only on the primary**: spatial connections to any region other than the agent's region always have their send track disabled ("peers don't want to hear this agent from multiple regions as that'll echo", `:3776-3794`). In `SESSION_UP`, the track is enabled only when `!muted && primary`.
* Audio is **received and played from every connection**; libwebrtc mixes them.
* Position updates go to **every** connection of every spatial session that is `SESSION_UP` (`:2078-2092, 2930-2936`).

### 2.4 Parcel session

* Session key `"<regionUUID>-<parcelLocalID>"` (decimal local ID). One connection only, to the agent's region, with `parcel_local_id` in the provisioning body (`:2478-2485`). No neighbour connections (the base `processConnectionStates` never adds any).
* It is spatial: positions are sent, primary is computed the same way (it is primary while the agent is in that region).

### 2.5 Ad-hoc (group, conference, P2P) session

* Session key = `channel_uri`. One connection to the agent's region with `channel_type: "multiagent"` (§1.4). Not spatial: no positions are sent (`sendData` is a no-op for this session type, `llvoicewebrtc.h:397-398`), `primary` stays true, so its join is `{"j":{"p":true}}`.
* While in an ad-hoc call the spatial loop does nothing (`inSpatialChannel()` is false); leaving the call returns to spatial processing on the next tick.
* P2P sessions report "joined" only when the other party's join arrives, and "left" when only the agent remains (`:1427-1430, 1541-1544`).

### 2.6 Tear-down and re-make

* Starting any new session (`startEstateSession`, `startParcelSession`, `startAdHocSession`) first calls `leaveChannel(false)`, which **shuts down the current and pending sessions immediately**, i.e. it is break-before-make between estate and parcel (`:1566-1592, 1703-1720`). Their connections each go through logout → close in the background while the new session connects.
* A session object is removed once all of its connections are gone (`:2314-2332`). If a session with the same key is started while the old one is still shutting down, the old object is revived instead of creating a new one (`:2220-2242, 2286-2289`); its connections keep their shut-down flags, so they still finish closing, but an estate session will create new connections for the current neighbour set.
* **Region crossing (walking)**: estate session is unchanged; the primary flag moves to the new region's connection (which already exists if it was within 100 m), the old region's connection becomes secondary (mic disabled, join re-sent without `p`), and is closed once more than 100 m away. Parcel channels are re-evaluated from the new region's parcel.
* **Teleport**: at teleport start `setHidden(true)` (`llagent.cpp:4139`): device-level mute immediately, all sessions mic-muted, position sending stops. When the teleport request is cleared on arrival, or on failure, `setHidden(false)` (`llagent.cpp:4109, 4228`): device unmute after a 200 ms delay (if the user is not muted), sessions get the user's mute state back, position recomputed and force-sent (`llvoicewebrtc.cpp:1061-1086`). The neighbour recomputation then drops the old regions and connects the new ones; the estate session object itself survives.
* **Parcel change**: covered by step 3 of §2.2, every tick.
* **Voice disabled by user**: all sessions shut down (`cleanUp`), and the audio devices are released (§4.3).

---

## 3. The data channel

### 3.1 Channel parameters

Created by the viewer before the offer (`llwebrtc.cpp:1581-1590`):
* label `"SLData"`
* `DataChannelInit`: `ordered = true`; reliable (no `maxRetransmits` / `maxRetransmitTime`); `negotiated = false` (in-band DCEP); `protocol` empty; id auto.
* The viewer also accepts a server-created data channel (`OnDataChannel`), which replaces its own (`:1829-1837`).
* All messages are UTF-8 JSON text (`binary = false`). Received binary messages are logged and dropped (`llvoicewebrtc.cpp:3400-3404`). Sends are posted to the network thread.
* The viewer only treats the data channel as usable after the peer connection is `kConnected` and the channel reports `kOpen`.

### 3.2 Messages the viewer sends

All keys are short on purpose. Numbers are JSON integers.

**Join** (`sendJoin`, `llvoicewebrtc.cpp:3633-3650`)

```json
{"j":{"p":true}}     // this connection is the agent's primary (current-region / ad-hoc) server
{"j":{}}             // non-primary (neighbour region) connection
```

Sent: once when the data channel first becomes available (for spatial connections this first join is always `{"j":{}}`, because `primary` was reset to false at `SESSION_ESTABLISHED`), then again on the very next tick with `{"j":{"p":true}}` if the connection is in fact primary, and again on every later primary/secondary flip (`:3226-3274`). The server answers by echoing a `"V"` version string for the agent's own ID (§3.3).

**Position / heading** (`sendPositionUpdate`, `:1318-1357`)

```json
{"sp":{"x":X,"y":Y,"z":Z},
 "sh":{"x":QX,"y":QY,"z":QZ,"w":QW},
 "lp":{"x":X,"y":Y,"z":Z},
 "lh":{"x":QX,"y":QY,"z":QZ,"w":QW}}
```

| Key | Meaning |
|---|---|
| `sp` | speaker (avatar mouth) position: **global** coordinates in **centimetres**, each component `(int)(metres * 100)` (truncation toward zero) |
| `sh` | speaker heading: avatar root rotation quaternion, components in order x, y, z, w, each `(int)(q * 100)` |
| `lp` | listener (ear) position, same units and frame as `sp`, already tethered to within 50 m of `sp` |
| `lh` | listener heading quaternion, same encoding as `sh` |

Frame and conventions in §5. Rate: checked every 100 ms (`UPDATE_THROTTLE_SECONDS`, `:107, :688`), sent only if something is "dirty" or forced; never more than once per tick. Forced (sent even if unchanged) when a spatial connection reaches `SESSION_UP` and when un-hiding after teleport. Not sent while hidden (teleporting), and only to connections in `SESSION_UP`. All four fields are always present together.

**Per-peer mute (local block)** (`setUserMute`, `:2917-2925`)

```json
{"m":{"<agent-uuid>":true}}      // stop receiving this agent
{"m":{"<agent-uuid>":false}}     // resume
```

Sent on all connections of every session that has that participant, when the viewer's block list changes for that agent's voice (`:2022-2029`; note the SL mute-list flag semantics there: voice is muted when the `flagVoiceChat` bit is **clear**).

**Per-peer gain** (`setUserVolume`, `:2907-2915`)

```json
{"ug":{"<agent-uuid>":N}}
```

`N` is an unsigned integer = `volume * 220` (`PEER_GAIN_CONVERSION_FACTOR`, `:102`), where `volume` is the viewer's per-speaker volume slider in 0.0-1.0 (default 0.5 → 110). Sent on all connections of every session that has that participant.

**Automatic mute/gain on join** (`:3479-3490, 3581-3596`): when a received message contains a `"j"` for a participant, the viewer immediately replies on the same connection with one combined message carrying `"m"` for any such participant on the user's voice block list and `"ug"` for any participant with a stored non-default volume:

```json
{"m":{"<uuid>":true},"ug":{"<uuid>":N}}
```

Here the gain factor is **200**, not 220 (an inconsistency in Linden's code; `:3488`). Only keys with content are included; nothing is sent if both are empty.

**Not sent**: no keepalive or ping, no "leave", no own-mute message (mute is done purely by disabling the send track and zeroing gain locally, §4.6), no speaker-volume message.

### 3.3 Messages the viewer receives

Shape (`OnDataReceivedImpl`, `:3366-3598`): a JSON object whose keys are agent UUID strings; each value is an object of updates for that agent. Keys that do not parse as a UUID (e.g. test clients) and non-object values are skipped.

```json
{
  "a1b2...-uuid": {"j":{"p":true}},
  "c3d4...-uuid": {"p":42,"v":true},
  "e5f6...-uuid": {"l":true},
  "<own-uuid>":   {"V":"<server version string>"},
  "g7h8...-uuid": {"m":true}
}
```

| Key | Type | Meaning and viewer handling |
|---|---|---|
| `j` | object | Participant joined. Optional `j.p` (bool) = this server is that participant's primary. The viewer **adds** the participant only if `j.p == true` or the connection is non-spatial; joins reported by a participant's non-primary servers are ignored to avoid duplicates. A join also triggers the mute/gain reply above. |
| `l` | bool | Participant left (only acted on when `true`). Removed only if the participant's recorded region equals this connection's region; leaves about the agent itself are ignored. |
| `p` | int | Audio power, `level * 128` (so 0-128 for level 0.0-1.0; the code just divides by 128.0). Accepted from any connection for an existing participant. |
| `v` | bool | Voice activity (VAD): participant is speaking. |
| `m` | bool | Moderator (estate) mute state of that participant. Spatial: only honoured from the primary region's connection or if the same message carried `j.p:true`. If it arrives before the participant exists, the viewer retries applying it once after 1.5 s. For the agent's own ID it drives the "you were muted by the estate" notice. |
| `V` | string | Voice server version; only read when the key is the agent's own ID (the reply to a join). |

Participants are tracked per session (shared by all of its connections), each tagged with the region of the connection that added it (`:1453-1498`). When a connection finishes closing, all participants tagged with its region are removed from the current session (`:1141-1154`). The agent adds itself when the agent-region connection is established (`:1119-1123`).

### 3.4 Speaking indicator

* For other avatars: `getCurrentPower(id)` returns the participant's level (`p/128`) **only while `v` is true**, else 0; `getIsSpeaking(id)` returns `v` (`:1917-1962`). The UI (`lloutputmonitorctrl.cpp:125-189`) clamps power to 0-1 and with `OVERDRIVEN_POWER_LEVEL = 0.7` picks: off (power 0 and not talking), "on" below 0.233, level 1 below 0.467, level 2 below 0.7, overdriven above.
* For the agent itself (`updateOwnVolume`, `:1362-1371, 2063-2076`): not from the server. Every 100 ms, `dB = -20*log10(energy)` where `energy` is the smoothed RMS of the processed capture signal (§4.4); `level = 0.18 - 0.005 * dB`; speaking if `level > 0.30`. libwebrtc's `AudioBuffer` holds float samples on the int16 scale, so `energy` is roughly 0-32767; e.g. RMS 1000 → -60 dB → level 0.48 (speaking); RMS 10 → -20 dB → 0.08. When muted the level is forced to 0.

---

## 4. libwebrtc setup (m144 API)

### 4.1 Threads (`llwebrtc.cpp:304-322`)

* `webrtc::InitializeSSL()`; libwebrtc logging routed to the viewer's log via a `LogSink` added with `AddLogToStream(sink, LS_VERBOSE)`; `LogToDebug(LS_NONE)`.
* Network thread: `Thread::CreateWithSocketServer()`; worker thread and signaling thread: `Thread::Create()`. All started explicitly and named.
* An `Environment` is built with `CreateEnvironment(CreateDefaultTaskQueueFactory())` (`:289`) and is used for the ADM and the peer connection objects. (The APM is built with a separate plain `CreateEnvironment()`, `:355`.)
* All peer-connection calls are posted to the signaling thread; data-channel sends to the network thread; device work to the worker thread. Observer callbacks into the viewer come on libwebrtc threads and the viewer re-posts them to its main-thread work queue before touching state (`llvoicewebrtc.cpp:2662-2689, 2807-2887, 3381-3384`).

### 4.2 Audio device module (`llwebrtc.cpp:324-348`; `llwebrtc_impl.h:189-359`)

Created on the worker thread (BlockingCall):

```
scoped_refptr<AudioDeviceModule> CreateAudioDeviceModule(const Environment& env,
        AudioDeviceModule::AudioLayer audio_layer, bool bypass_voice_processing = false);
```

called with `kPlatformDefaultAudio`; if that returns null or `Init() != 0`, fall back to `kDummyAudio` so the factory can still be built. The real ADM is wrapped in a forwarding `AudioDeviceModule` subclass that:

* Inserts a proxy `AudioTransport` in `RegisterAudioCallback`: captured audio goes to the engine's transport first, then the proxy computes a smoothed microphone RMS (30 × 10 ms frames) for the tuning meter; playout calls are delegated to the engine only.
* Makes `Terminate()` a no-op (libwebrtc would otherwise terminate the ADM when the last peer connection goes); the app calls the inner `Terminate` itself.
* Makes `InitRecording()`, `StartRecording()` and `StopRecording()` no-ops so libwebrtc's send streams cannot start or stop the mic on their own; the app uses private `ForceInitRecording(AudioCategory)`, `ForceStartRecording()`, `ForceStopRecording()` that call the inner ADM.
* Blocks `StartPlayout()` while in tuning mode.
* Forwards everything else, including the Linden-patched `SetObserver(AudioDeviceObserver*)` (device hot-plug notifications → `OnDevicesUpdated()` → re-enumerate on the worker thread) and `InitPlayout/InitRecording(AudioCategory category = AudioCategory::kMedia)` (patched signatures in `api/audio/audio_device.h:58-62, 161-164, 269, 291-296`).
* After `Init()`, built-in (hardware/OS) AEC, AGC and NS are queried and **disabled**, and disabled again after every device change and config change: all processing is done by the software APM (`llwebrtc.cpp:342-347, 625-648, 731-734`).

Device selection on Windows: device index into the enumerated list, or `WindowsDeviceType::kDefaultDevice` (-2) for "Default" (`:47-53, 687-718, 755-795`). Recording: `SetRecordingDevice`, `InitMicrophone`, `SetStereoRecording(false)`, disable built-ins, `ForceInitRecording(category)`, `ForceStartRecording`. The category is `kMedia` when "stop capture while muted" is on (default) and `kCommunications` otherwise. Playout: `SetPlayoutDevice`, `InitSpeaker`, `SetStereoPlayout(true)`, `InitPlayout()`, `StartPlayout()`.

### 4.3 When devices run

* Voice enabled → `Init()` and deploy devices (start capture; start playout only if a connection exists). Voice disabled → `ForceStopRecording`, `StopPlayout`, inner `Terminate` (`:886-913`).
* Playout is started only when a peer connection reaches `kConnected` (avoids a buzz from an idle output device), and stopped when the last peer connection is freed (`:1271-1374`).
* Setting `StopMicCaptureWhenMuted` (default **1/true**, `settings.xml`): capture is stopped while muted or while no connection's audio is established, and restarted on unmute. With it off, capture runs the whole time voice is enabled (no AEC cold start on unmute).

### 4.4 Audio processing (`llwebrtc.cpp:350-387, 576-623`)

APM built with `BuiltinAudioProcessingBuilder`, with a capture **post-processing** `CustomProcessing` module installed via `SetCapturePostProcessing(...)`, then `Build(env)`. That custom module (`:178-258`), on each 10 ms frame (skipped if < 480 frames), multiplies the processed capture signal by the mic gain (ramping over 20 ms after a 30 ms hold whenever the target gain changes, which is how mute fades out), and records a smoothed RMS for the own-speaking level (§3.4).

`AudioProcessing::Config` applied at init and by `setAudioConfig`:

| Field | Value |
|---|---|
| `echo_canceller.enabled` | true (setting `VoiceEchoCancellation`, default true) |
| `echo_canceller.mobile_mode` | false |
| `gain_controller1.enabled` | false |
| `gain_controller2.enabled` | true (setting `VoiceAutomaticGainControl`, default true) |
| `gain_controller2.adaptive_digital.enabled` | true |
| `high_pass_filter.enabled` | true |
| `noise_suppression.enabled` / `.level` | true / `kVeryHigh` (setting `VoiceNoiseSuppressionLevel` 0-4, default 4: 0 = off, 1 = kLow, 2 = kModerate, 3 = kHigh, 4 = kVeryHigh) |
| `transient_suppression.enabled` | true |
| `pipeline.multi_channel_render` / `multi_channel_capture` | true / true |

Then `Initialize(ProcessingConfig)` with all four streams (input, output, reverse input, reverse output) at 48000 Hz, 2 channels.

Pre-gain: "mic gain" (`AudioLevelMic`, default 1.0) is applied **after** the APM, inside the custom post-processor, not as an ADM volume. `setSendVolume` (track source volume × 5) exists but the viewer never calls it.

### 4.5 Peer connection factory (`llwebrtc.cpp:389-398`)

m144 signature (`api/create_peerconnection_factory.h:37-49`):

```
scoped_refptr<PeerConnectionFactoryInterface> CreatePeerConnectionFactory(
    Thread* network_thread, Thread* worker_thread, Thread* signaling_thread,
    scoped_refptr<AudioDeviceModule> default_adm,
    scoped_refptr<AudioEncoderFactory> audio_encoder_factory,
    scoped_refptr<AudioDecoderFactory> audio_decoder_factory,
    std::unique_ptr<VideoEncoderFactory> video_encoder_factory,
    std::unique_ptr<VideoDecoderFactory> video_decoder_factory,
    scoped_refptr<AudioMixer> audio_mixer,
    scoped_refptr<AudioProcessing> audio_processing,
    std::unique_ptr<AudioFrameProcessor> audio_frame_processor = nullptr,
    std::unique_ptr<FieldTrialsView> field_trials = nullptr);
```

Called with: the three threads, the wrapped ADM, `CreateBuiltinAudioEncoderFactory()`, `CreateBuiltinAudioDecoderFactory()`, null video encoder/decoder factories, null audio mixer (default mixer), and the APM above. One factory is shared by all connections.

### 4.6 Per connection: configuration, tracks, offer (`llwebrtc.cpp:1527-1645`)

`RTCConfiguration`:
* `servers`: one `IceServer` whose `urls` are `stun:stun1.<grid>.secondlife.io:3478`, `stun:stun2.<grid>.secondlife.io:3478`, and for grid `agni` (main grid) also `stun:stun3.agni.secondlife.io:3478`; `<grid>` is the lower-cased grid login ID (`agni`, `aditi`, ...). No username/password, no TURN (`llvoicewebrtc.cpp:3116-3135`).
* `sdp_semantics = kUnifiedPlan`.
* `set_min_port(60000)`, `set_max_port(60100)` (local UDP port range).
* Everything else default (m144: `bundle_policy = kBundlePolicyBalanced`, `rtcp_mux_policy = kRtcpMuxPolicyRequire`).

Creation order on the signaling thread:
1. `factory->CreatePeerConnectionOrError(config, PeerConnectionDependencies(observer))`. Failure → renegotiation-needed (retry).
2. `CreateDataChannelOrError("SLData", &init)` (§3.1), register the data-channel observer. This is done before the audio track is added. As far as I know libwebrtc's unified-plan initial offer puts transceiver m-lines first and the `application` (SCTP) m-line after them, so the offer should come out as audio (mid `0`) then data (mid `1`), BUNDLEd. That ordering is libwebrtc behaviour, not something this code sets. Follow the same call order to get the same offer.
3. `AudioOptions`: `auto_gain_control = true`, `echo_cancellation = true`, `noise_suppression = true`, `init_recording_on_send = false`. `CreateAudioSource(options)`.
4. `CreateLocalMediaStream("SLStream")`; `CreateAudioTrack("SLAudio", source)`; `track->set_enabled(false)`; add to the stream; `peerConnection->AddTrack(track, {"SLStream"})`.
5. For each sender and receiver, `SetParameters` with a fresh `RtpParameters` holding one opus codec (48000 Hz, 2 channels, `stereo=1`, `sprop-stereo=1`). This is effectively a no-op: a sender rejects `SetParameters` without a prior `GetParameters` (no transaction id), and receiver `SetParameters` is a deprecated stub. The same is done in `OnAddTrack` for remote tracks. A new client can skip this; the SDP munging (§4.7) is what actually requests stereo.
6. `CreateOffer(observer, RTCOfferAnswerOptions{})` with default options (no `offer_to_receive_*`; the sendrecv audio transceiver from `AddTrack` covers receive).

On `CreateSessionDescriptionObserver::OnSuccess`: munge the SDP (§4.7), hand the munged text to the viewer (`OnOfferAvailable`, which triggers provisioning), then `SetLocalDescription(CreateSessionDescription(SdpType::kOffer, munged), observer)`. The offer is passed on before `SetLocalDescription` completes; local ICE gathering starts after it.

On the provisioning answer: `SetRemoteDescription(CreateSessionDescription(SdpType::kAnswer, sdp), observer)`; on completion release cached candidates (§1.6).

### 4.7 SDP munging of the offer (`llwebrtc.cpp:2024-2068`)

Intent ("bump up the send audio rate to 48k", "force mono down, stereo up"): for the opus payload type found from the `a=rtpmap:<pt> opus/<rate>/2` line:

* rewrite that line as `a=rtpmap:<pt> opus/48000/2`;
* make the opus fmtp parameters
  `minptime=10;useinbandfec=1;stereo=1;sprop-stereo=1;maxplaybackrate=48000;sprop-maxplaybackrate=48000;sprop-maxcapturerate=48000`.

Byte-level quirk to be aware of: the code reads lines with `getline` on `'\n'` (keeping each line's trailing `'\r'`), writes the rewritten rtpmap line with only `"\n"`, and for the fmtp line writes the **original** line (still ending in `'\r'`) immediately followed by the new `a=fmtp:<pt> ...` text and `"\n"`. So Linden's actual offer contains the original fmtp text, a bare CR, and the new fmtp on what LF-splitting parsers see as the same line. Every other line keeps CRLF. Recommendation for a new client: produce a clean SDP with CRLF line endings, the rtpmap line as above, and a **single** opus fmtp line with the parameter list above. That is the evident intent and is what a CR-or-LF line-splitting parser (as used by Janus) sees as the final fmtp line.

The answer SDP is never munged.

### 4.8 Mute

Two layers (`llvoicewebrtc.cpp:1758-1798, 2889-2896, 3776-3794`; `llwebrtc.cpp:1206-1265, 1703-1760`):

1. **Device level** (global, one call for all connections): `setMute(muted, delay)`. Sets the post-APM gain target to 0 (fade: 30 ms hold, 20 ms ramp) or back to the mic gain. If `StopMicCaptureWhenMuted` is on, capture is stopped after `delay` ms (the viewer passes 500 ms on mute, 0 on unmute) and re-initialised and restarted on unmute (with a sequence number so a stale delayed stop cannot stop a newer start).
2. **Per connection**: `setMute(bool)` posts to the signaling thread and calls `track->set_enabled(!mute)` on every sender's track. The first mute after creation briefly enables then disables the track (works around a stuck OS "microphone in use" indicator). New connections start with sender tracks disabled; when audio is established the viewer immediately mutes and later applies the real state (§1.8). Spatial non-primary connections are always disabled.

So muting does not renegotiate, does not remove the track, and does not tell the server anything; the RTP stream keeps flowing with silence/disabled-track frames.

### 4.9 Remote audio playback and volume

* Remote audio is rendered by libwebrtc's own default mixer to the ADM's playout device; the viewer adds no sink. `NeedMorePlayData` goes straight to the engine (`llwebrtc.cpp:129-159`). Stereo playout is enabled.
* Master voice volume (0-1) per connection: for every receiver, every stream, every audio track, `track->GetSource()->SetVolume(volume)` (`:1762-1785`). Applied when the connection is established and whenever the user changes it.
* Per-speaker volume and blocking are server-side via the `ug` and `m` data-channel messages (§3.2), because the server delivers a mixed or forwarded stream.
* Tuning mode disables receiver tracks (`enable(false)`) and sender tracks, and stops playout.

### 4.10 Peer-connection state handling (`llwebrtc.cpp:1871-1939`)

| PeerConnectionState | Handling |
|---|---|
| `kConnected` | Start playout; post `OnAudioEstablished` (viewer: `SESSION_ESTABLISHED`). |
| `kFailed` | `OnRenegotiationNeeded` immediately (viewer: retry with back-off, logout, full reconnect). |
| `kDisconnected` | Schedule a check after 10 s; if still `kDisconnected` and no newer disconnect happened, `OnRenegotiationNeeded`. |
| others | Ignored. `OnIceConnectionChange`, `OnSignalingChange`, libwebrtc's own `OnRenegotiationNeeded` are ignored. |

"Renegotiation" is never an in-place re-offer or ICE restart: it always closes the PeerConnection and builds a new one with a new offer and a new provisioning request (and so a new `viewer_session`).

Close (`closeOnSignalingThread`, `:1442-1506`): close the data channel, disable all sender tracks, `PeerConnection::Close()`, remove tracks from the local stream, drop the PC, then notify `OnPeerConnectionClosed` (always, even if no PC was ever created). The same wrapper object is reused for the next `initializeConnection`.

Stats: every ~2 s while `SESSION_UP`, `GetStats` (only when `kConnected` and no request pending) for RTT, outgoing bitrate, packet loss, jitter and jitter-buffer delay; display only (`llvoicewebrtc.cpp:3276-3281, 3652-3745`). Note: a pending `GetStats` makes `Close()` block, so stats are suppressed during shutdown.

### 4.11 Shutdown (`llvoicewebrtc.cpp:336-427`; `llwebrtc.cpp:410-573`)

1. Mark all sessions shut down; pump the state machines for up to 3 s so each connection closes itself (logout POSTs are skipped while the app is exiting).
2. Library terminate, on a helper thread with a 10 s overall budget: unregister device observers; drain the signaling and worker threads; post device stop (stop recording and playout) to the worker; close remaining connections inline on the signaling thread; drop the factory on the signaling thread; terminate the ADM on the worker thread; destroy threads in order signaling, worker, network. On timeout, detach and leak rather than risk a crash.

---

## 5. Position conventions

From `updatePosition`, `setListenerPosition`, `setAvatarPosition`, `enforceTether` (`llvoicewebrtc.cpp:1176-1309`).

* **Coordinate frame**: Second Life **global** coordinates (`LLVector3d`), metres: global = region origin (grid x × 256, grid y × 256, 0) + region-local position. X east, Y north, Z up. Sent ×100 as integer centimetres (int32; global coordinates up to roughly 21,000 km fit).
* **Speaker position (`sp`)**: the agent avatar's global position plus **1.0 m on Z** ("head height"). It is updated (marked dirty) only when it moves more than 0.1 m (squared distance > 0.01).
* **Speaker heading (`sh`)**: the avatar's root joint world rotation as a quaternion (x, y, z, w; SL convention: an identity rotation faces +X/east). Updated only when it differs and `|dot(old,new)| < cos(2°)`, i.e. a rotation of more than about 4°.
* **Listener position/heading (`lp`/`lh`)** depend on setting `VoiceEarLocation` (default **0**):

| Value | Listener position | Listener rotation |
|---|---|---|
| 0 camera (default) | camera origin (converted from agent-region coordinates to global) | camera quaternion |
| 1 avatar | speaker position | avatar rotation |
| 2 mixed | speaker position | camera quaternion |

  (Modes 1 and 2 read the speaker position stored on the previous tick, a one-tick lag in Linden's code.) The SL camera frame has its look-at along local +X, left +Y, up +Z, and its quaternion is that frame's rotation in world space.
* **Tether**: the listener position is clamped to at most **50 m** (`MAX_AUDIO_DIST`) from the speaker position, along the line between them. The server also enforces this using the simulator's own view of the avatar, so sending a farther position does not help eavesdropping. Listener position is marked dirty when the tethered value moves more than 0.1 m; listener rotation is marked dirty on **any** change (no threshold), so a moving camera produces updates every tick.
* Velocity is always zero and is not sent.
* Quaternion and position values are truncated, not rounded.
* The same position message goes to every spatial connection (all regions), not converted per region.
* The neighbour search (§2.3) uses the speaker position.

---

## 6. Things a new client must do or will get wrong

1. **Child-region caps.** Neighbour connections provision through each neighbour region's own `ProvisionVoiceAccountRequest` and `VoiceSignalingRequest`. Without seed caps for child regions you get only the current region and will not hear people across borders. Also cache each region's SimulatorFeatures: a region without `VoiceServerType: "webrtc"` must not get a connection (and the agent region's estate connection is torn down if it lacks it).
2. **Order of steps per connection**: create PC → create data channel `SLData` → create disabled audio track and `AddTrack` → `CreateOffer` → munge → POST offer (do not wait for `SetLocalDescription` to finish) → `SetLocalDescription(munged)` → on HTTP answer `SetRemoteDescription(answer)` → only then start trickling candidates (hold earlier ones) → POST `{"candidate":{"completed":true}}` when gathering completes → wait for `kConnected` → wait for data channel open → send `{"j":{}}` / `{"j":{"p":true}}` → send a forced position → unmute the primary's track.
3. **Trickle shape**: `candidates` (array of `{sdpMid, sdpMLineIndex, candidate}`) vs `candidate: {completed: true}`; candidate strings without the `candidate:` prefix and without trailing extension attributes; always include `viewer_session` and `voice_server_type: "webrtc"`.
4. **`viewer_session` is per connection** and changes on every reconnect. Keep it with the connection and use it for its trickle and logout.
5. **Close politely**: POST `{"logout":true, viewer_session, voice_server_type}` to the same region's provisioning cap before closing the PC (except on app exit).
6. **Primary handling**: exactly one spatial connection (the agent's current region) should send `{"j":{"p":true}}` and have its mic track enabled. Re-send join when that changes. Neighbour connections send `{"j":{}}` and keep the mic disabled, or other users hear you twice (echo).
7. **Ignore duplicate joins**: only add a participant from a spatial connection when its join has `p:true`; only remove on `l:true` from the connection whose region added it; accept `p`/`v` from any connection.
8. **Units**: positions in integer centimetres in global coordinates, quaternions ×100 in x,y,z,w order; avatar position raised 1 m; listener tethered to 50 m.
9. **Throttle**: one position message per 100 ms at most, and only when changed (thresholds §5), but always force one on (re)connect and after teleport.
10. **Teleport**: mute and stop sending positions at teleport start; unmute (200 ms delay) and force a position after arrival.
11. **Parcel/estate decision** is from cached region flag bit 28 and parcel flag bits 29/30, re-evaluated continuously; `ParcelVoiceInfo` only updates those flags. A private parcel sends `parcel_local_id`; estate never does. Both use `channel_type: "local"`.
12. **Retries**: back off 0.5-1.5 s growing toward 10 s on ICE/peer-connection failures; HTTP 409 = full, 401 = locked. Reconnect means a brand-new PeerConnection and offer.
13. **libwebrtc ADM**: libwebrtc will start/stop recording on its own when send streams start or stop and will terminate the ADM when the last PC closes; Linden wraps the ADM to stop all of that and control capture/playout explicitly. Without a similar wrapper, mute-by-track still works but the OS mic indicator and device lifetime will behave differently. Start playout only once connected (avoids output buzz).
14. **Disable OS/hardware AEC/AGC/NS** and rely on the software APM, or the two fight.
15. **Data channel must be ordered and reliable**, created by the client (in-band negotiated), label exactly `SLData`.
16. **No keepalive** is needed on the data channel; liveness is ICE/DTLS.
17. **Per-peer gain factor**: Linden uses ×220 when the user moves a slider and ×200 when re-applying a stored volume on join. Pick one consistently (×220 makes the default 0.5 map to 110); the server-side unity point is not documented in the viewer.
18. **Ad-hoc calls** use `channel_type: "multiagent"`, `channel`, `credentials` from `ChatSessionRequest` (`method: "call"`), no position messages, and suspend spatial voice while active.
