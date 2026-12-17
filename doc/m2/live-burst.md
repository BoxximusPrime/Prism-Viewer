# Initial live session and burst fix

The user performed the first live interaction with the pre-fix Release executable identified in [the archived manifest](artifacts/2026-11-03-session/manifest.json). The [fixed-field evidence](artifacts/2026-11-03-session/live-initial.jsonl) and [summary](artifacts/2026-11-03-session/live-initial-summary.json) contain no credentials, session identifiers, URLs, addresses, or packet payloads.

The first attempt entered a region, remained online for more than 105 seconds, and received a validated logout reply. Its final counters recorded 1,710 inbound packets, 256 decoded land patches, 96 received but undecoded object messages, one decoded removal, and 24 capability events. The evidence records the removal count, not the removed object's ID. Malformed packets, retries, and dropped world events were zero.

Two subsequent entries reached online but failed during the first terrain burst. Each recorded a `world_overflow` failure at 121 decoded patches and one dropped event. The old queue allowed only 120 total queued items, including region and movement metadata, before reporting overflow. Those attempts did not reach a clean logout.

The revised queue admits 1,280 world events and separately reserves 16 control slots. Its local regression pauses the consumer for at least 150 ms while retaining Region, Movement, 1,024 reference-decoded terrain patches, and 254 removals. It checks every terrain sample, preserves terminal failure under control pressure, rejects the next world event explicitly, and verifies capacity after draining. The new regression fails against the archived pre-fix code and passes against the fix. The revised Release build passed 17/17 CTests; its source and executable identities are in [the fix manifest](artifacts/2026-11-03-session-burst-fix/manifest.json).

On this MSVC x64 Release build, `sizeof(Event)` is 1,200 bytes: 1,296 full queue slots contain 1,555,200 bytes of inline event storage. Deque bookkeeping and bounded strings add overhead. Draining into a vector can temporarily allocate another 1,555,200 bytes of inline event storage while the queue is being emptied. These are CPU-side limits, not GPU or resident-memory measurements.

## Live retry

The user then logged in twice in the same application instance using the fixed Release build. Both attempts progressed through authentication, circuit entry, capability discovery, online updates, and a validated logout reply. The first logout used the UI; the second used normal window close. The [accepted fixed-field trace](artifacts/2026-11-03-session-burst-fix/live-accepted.jsonl) and [summary](artifacts/2026-11-03-session-burst-fix/live-accepted-summary.json) cover 267 validated records. Their SHA-256 identities are `fe0159c759e7fa5a6c2e125849d61c4d2a939394cce75d8e49532c33a46fbb96` for the trace and `dc9b58dcc82f2ca383dfbb9c2e5473e2bfcd6177c7c3e0354be3c382c72bed0c` for the executable.

| Session | Login to online | Online before logout | Land patches | Object messages received, undecoded | Capability events | Logout replies |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| First | 2.015 s | 61.005 s | 256 | 45 | 20 | 1 |
| Second | 2.163 s | 196.447 s | 256 | 45 | 26 | 1 |

Both sessions recorded zero malformed packets, retries, or world-event drops. These results pass M2's basic live-session exit checks on this host. They do not verify live MFA/terms challenges, render the connected region, or establish viewer performance.
