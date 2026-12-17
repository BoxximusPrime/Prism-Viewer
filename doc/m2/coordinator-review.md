# M2 coordinator review

Status: M2 accepted locally on 2026-11-03. The fixed build passed two live entries with sustained decoded terrain and capability traffic, explicit logout/relogin, and confirmed logout on normal window close. The limits below remain explicit; live geometry rendering belongs to later milestones.

The Terra worker owns implementation. The coordinator reviews the boundaries and independently verifies the finished changes. The preserved M1 source snapshot is `build/m2-m1-snapshot.zip`, SHA-256 `09deabb58e53e14420ac465e1cb9f21ec46c4b9775f16d9cdb57af5e1efef727`. Historical M1 benchmark evidence remains separate.

## Acceptance scope

- RmlUi controls over the moving offline scene: real backdrop blur, open/close animation, reduced motion/transparency, keyboard focus, clipboard/IME, DPI and clipping. RML/RCSS reload preserves application state and usable drafts/focus; invalid edits keep the last working interface.
- Independent HTTPS/XML-RPC authentication, explicit challenge/error controls, capability discovery and EventQueueGet, reliable simulator circuit, region handshake and movement completion, continued decoded world updates, keepalives and camera updates.
- Bounded parsing, network queues and retries; cancellation and late-result protection; no credentials, password-equivalent hashes, session identifiers or capability URLs in logs or replay artifacts.
- Automated timeout, rejection, dropped-connection and repeat-session coverage; Release and graphics-validation regression checks; measured UI/blur cost and memory with stated timer boundaries.
- User-entered live login, confirmed region entry and usable updates, clean logout, then a second login/logout. Authentication success alone does not satisfy this gate.

M2 does not require live region geometry rendering. The offline scene must not be presented as the logged-in region. Later geometry milestones retain their own acceptance checks.

## Protocol review notes

Behavior is checked against `E:/BoxxyViewer/scripts/messages/message_template.msg` and the existing viewer's login/startup/event-poll handlers. These are references, not production dependencies. Prism's implementation must remain independently authored.

The [Linden MFA description](https://wiki.secondlife.com/wiki/User:Brad_Linden/Login_MFA) requires `token` and `mfa_hash` fields even when initially empty. An MFA challenge retries with the user's token. This milestone does not need persistent credentials or a saved MFA hash. Terms or other consent challenges require explicit user interaction in Prism.

The reference startup waits for the `UseCircuitCode` acknowledgement, sends `CompleteAgentMovement`, and receives `AgentMovementComplete` with the confirmed position. `RegionHandshakeReply` enables object delivery; its cache-empty flag is relevant because Prism has no object cache. Camera coordinates and compressed quaternion representations must match the wire protocol rather than the offline renderer's coordinates.

The [login sequence wiki](https://wiki.secondlife.com/wiki/Login_sequence) explicitly describes itself as third-party research, and its two-second handshake workaround is not an authoritative protocol requirement. Prefer verified ordering and measured live behavior over an unexplained delay.

Capability long-polling must not block UDP acknowledgements or keepalives. Normal long-poll timeouts are different from an immediate repeated server failure. Cancellation and logout must stop both transports, and a new session must reject results from the previous session.

Diagnostics should be built from allowed state names and numeric counters. Logging a whole login response, HTTP URL/body, network packet or exception containing remote text can disclose secrets even if the obvious password field is removed.

## Results

The first dependency review found a Win32 text-conversion contract error in the pinned RmlUi backend: `ConvertToUTF8` sizes the output using the explicit UTF-16 length but converts using `-1`, which additionally requires a null terminator. A direct Windows API reproduction returned zero and error 122 for ASCII, accented text and a surrogate pair. This host happened to write the character bytes, but that is not a successful conversion. The worker's vendored backend now uses matching explicit lengths and checks conversion results. The original three file hashes match its provenance README. The independent `ui_platform` test passes valid Unicode round trips, malformed UTF-8/UTF-16 rejection and empty strings; it does not touch the user's clipboard.

The independent initial `build/review` build uses separately fetched dependencies and has D3D12/NVRHI validation enabled. Its first hidden `--ui-smoke` passed drawing, text input and resize with work in flight (12 UI draws, 90,509 pixels changed from the scene-only capture). The coordinator inspected the saved image. This is an early checkpoint, before blur and reload completion, not final M2 evidence.

Input review identified omitted `WM_IME_CHAR`/`WM_IME_REQUEST` handling and camera-release cleanup that could be skipped when the UI consumed a mouse-up. The worker addressed both. Subsequent desktop checks are recorded below; actual IME language composition and system clipboard interaction remain unverified.

A second independent hidden graphics-validation run passed the reload, focus, DPI and initial blur checkpoint. Desktop checks with synthetic text verified typing, draft retention across close/reopen, the hidden panel's exclusion from Tab navigation, and mouse/Space activation of reduced transparency. They exposed a separate action-button issue: default `tab-index: none` prevented Return/Space activation despite visible mouse-assigned focus. The worker added `tab-index: auto` so RmlUi's existing key handling applies. The coordinator's desktop retest confirmed Return opens Settings and Space closes it. The review window was closed and its exit verified. Actual IME language composition and system clipboard interaction remain unverified; synthetic Unicode/backend coverage is separate.

The initial sparse blur kernel was replaced with downsampling and separable Gaussian passes. The coordinator inspected the worker's image pair with the panel placed over geometry: scenery is softened, text remains sharp, and rounded corners do not visibly spill blur. The full-resolution scene copy lies outside the UI GPU query; the blur query is nested inside the UI query and must not be added to it as an exclusive cost.

The coordinator independently rebuilt the latest UI checkpoint in `build/review` with D3D12/NVRHI validation and passed all 11 tests then registered: XML, packets, UI platform, replay, scene, avatar CPU/GPU, graphics, renderer, renderer without tearing, and UI. This includes image deletion, missing stylesheet and consecutive invalid-image reload coverage. Review had found that returning a failed texture handle from the probe could cache a failure across later edits; the worker corrected the probe and added the consecutive-failure regression.

The UI cost report is [ui-cost.md](ui-cost.md). The coordinator verified all 38 archived source hashes and 12 artifact hashes, and independently reproduced the nine per-run metric summaries. Each run has 1,300 unique frame IDs, with measurements selected by frame ID after the first 300 frames. Median-of-run-medians application frame intervals were 0.1452 ms without UI, 0.1757 ms with UI but no blur, and 0.2069 ms with glass. These describe a bounded offline scene, not displayed FPS or live-viewer performance. Source identity, timer overlap, memory exclusions and subsequent code changes are recorded in the report.

An independently authored XML harness found two writer defects: U+FFFF was accepted, and a small finite double (`1e-7`) serialized as zero. The worker added XML character rejection and round-trip float formatting. The independent harness now passes malformed structures, numeric overflow/non-finite values, text/array limits, DTD rejection, small-double round trips and 2,000 deterministic mutated inputs. An independent packet harness passes fixed bytes for extra headers, raw ACK tails and fixed/medium IDs, zero runs at boundary lengths, maximum payload, the pending reliable-window limit, and 10,000 deterministic malformed inputs. These are focused checks, not exhaustive fuzzing claims.

HTTP review identified a cancellation lost-wakeup race between testing the stop predicate and entering a condition-variable wait. The worker synchronized the stop notification with the wait mutex. Callback context and request/read storage survive cancellation through `HANDLE_CLOSING`, matching the [WinHTTP callback lifetime contract](https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nc-winhttp-winhttp_status_callback). Automatic redirects, cookies and HTTP authentication are disabled; normal Windows certificate validation remains enabled.

The coordinator tested the actual HTTPS component against the public [HTTP testing service](https://httpbingo.org/) using synthetic payloads only. Echoes of 33-byte and 262,144-byte requests matched, including a 350,266-byte response spanning multiple reads. HTTP 307 was rejected without following its destination; 403 was classified as a status failure. Expired and hostname-mismatched certificate fixtures were both rejected as TLS failures. The public echo service rejected the larger request before a response over 2 MiB could be generated, so this run does not verify the response-size limit branch. No trust roots or certificate settings were changed, and no live account data was used.

The independent review build subsequently passed all eight session tests (3.38 seconds): XML/LLSD, packets, HTTP, message layouts, login replies, real loopback UDP circuit, session ownership and capability polling. The loopback fixture withholds the initial circuit acknowledgement, verifies retry before movement, then delivers entry, decoded reference terrain, removal and ping traffic before clean logout. It also checks missing-simulator timeout and a simulator disable after entry. The owner test now drives server rejection, cancellation of a stalled injected transport and a new generation through the real session owner. Its queue test is a focused handoff-boundary check, not a full network-overflow simulation.

Session review found and the worker corrected three ownership issues: dropped world events could leave an incomplete world marked online; online could precede capability discovery; and evidence flushes held the same mutex used by UI polling. World-queue overflow now stops the session with an explicit recoverable failure, online requires circuit entry and capability discovery, and evidence has a separate writer lock. Successful rapid empty event polls are paced with an interruptible wait. Nonsecret readiness and poll counters distinguish capability setup from UDP entry. Incoming object-message counts describe received, undecoded message envelopes; decoded terrain and removal events are separate.

The login request includes the published protocol's device identifier fields, using hashes of a network adapter address and the Windows volume serial. These identifiers are sent to the login service, not persisted in Prism diagnostics. MFA state is retained only during the active login attempt, including across a subsequent terms challenge. Remote challenge text is inserted as text nodes, not markup. A fixed official login authority and bounded same-authority redirects prevent password-equivalent requests from following arbitrary remote destinations.

All 17 tests passed in the independent graphics-validation build (5.37 seconds), including the integrated login UI. After the final logout-counter change, the independent build was rebuilt and the affected circuit, owner and UI checks passed again (2.09 seconds). The worker ran `build.bat --no-pause` from outside the project and passed all 17 Release tests. The quick-run launcher checks the new UI/glass shader assets.

The final UI check rejects a reload that changes the password input to plain text, preserves masked synthetic drafts across valid reloads, renders challenge markup literally, accepts dotted usernames and prevents a second queued Login activation from starting another attempt. An active circuit receives a bounded best-effort logout on normal app close; pending authentication is cancelled. `logout_replies` increments only for a validated simulator reply, so live evidence can distinguish a confirmed logout from local cancellation.

The frozen Release executable for the first live attempt has SHA-256 `70ad52e00e68d068c026cbdb773dc5d3d4cbbae64ae30d6e6690d4047f4b4382`. Its [manifest and source archive](artifacts/2026-11-03-session/manifest.json) preserve the checkpoint. The coordinator verified all 75 archived files against both their hashes and the sources at that checkpoint, and all 16 recorded build-output hashes. The user entered the prepared account directly in Prism; the coordinator inspected only records matching the documented fixed evidence schema. That initial checkpoint failed repeat-entry acceptance as described below.

## First live attempt: repeat-entry failure

The user entered the test account directly in Prism. Generation 1 reached online in 2.433 seconds, decoded 256 terrain patches, and remained online for 105.324 seconds before logout. Its final counters were 1,710 packets in, 312 out, 96 received object messages, one decoded removal, 24 capability events, and one validated logout reply. Malformed packets, retries and world drops were zero. The simulator confirmed logout in 35 ms; the application returned to offline in 36 ms.

Generations 2 and 3 authenticated and entered, then each failed with `world_overflow` 141 ms after online, at 121 decoded terrain patches with one dropped event. The 120-event handoff threshold was smaller than a complete normal 256-patch terrain arrival. Its explicit failure behavior prevented silently accepting an incomplete world, but the capacity was inadequate for a legitimate arrival burst. Repeat-login acceptance therefore failed at this checkpoint; the fixed build was subsequently accepted below.

The [initial live evidence](artifacts/2026-11-03-session/live-initial.jsonl) passed strict key/type/enum validation before archiving, and its [summary](artifacts/2026-11-03-session/live-initial-summary.json) identifies the original executable. No account identifiers, coordinates, capability addresses or packet bodies are included. The user closed Prism for the capacity fix and bounded-burst regression tests. The original source/build archive is preserved.

## Arrival-burst fix

The handoff now separately counts up to 1,280 world events and reserves 16 control slots. The bound accommodates a 1,024-patch decoder burst together with region/movement metadata and 254 additional world events. Control pressure cannot evict queued world events or replace the terminal failure with a counter sample. MSVC reports `sizeof(Event) == 1,200`: at most 1,555,200 inline event bytes, plus bounded string/deque storage and the transient drain vector. This is an M2 handoff bound, not a production object-streaming budget.

The revised regression pauses consumption for 150 ms, verifies all reference-decoded patch samples and metadata, checks explicit failure at the next world event, applies excess counter traffic, and verifies terminal-state retention and capacity recovery after draining. The coordinator compiled that new test against the archived pre-fix session sources: it failed at `paused consumer lost a valid world burst`. The same test passes against the fixed independent review build. This demonstrates that the regression catches the earlier implementation's defect.

The revised Release passed all 17 tests. The independent owner and graphics-validation UI checks also passed after rebuilding. The application target now explicitly compiles UTF-8 source; a hidden test checks the native window title against the intended Unicode text. The [new checkpoint](artifacts/2026-11-03-session-burst-fix/manifest.json) is separate from the initial archive, and the coordinator verified all 75 source hashes and 16 build-output hashes. The revised executable SHA-256 is `dc9b58dcc82f2ca383dfbb9c2e5473e2bfcd6177c7c3e0354be3c382c72bed0c`. This is the build that passed the final live gate.

## Accepted live repeat and shutdown

The user authenticated twice in the same Prism process, explicitly logging out between attempts. Each generation followed `authenticating -> connecting -> online -> logging_out -> offline`, with no failure state. The coordinator then closed the connected window normally with Alt+F4, verified the second simulator logout reply and offline transition, and confirmed that Prism exited.

| Observation | First session | Second session |
|---|---:|---:|
| Login to online | 2.015 s | 2.163 s |
| Online before logout | 61.005 s | 196.447 s |
| Logout to offline | 45 ms | 44 ms |
| Decoded terrain patches | 256 | 256 |
| Capability events | 20 | 26 |
| Capability polls started / completed | 20 / 19 | 28 / 27 |
| Packets received / sent | 1,001 / 191 | 3,006 / 397 |
| Received, undecoded object messages | 45 | 45 |
| Validated logout replies | 1 | 1 |
| Malformed packets / retries / world drops | 0 / 0 / 0 | 0 / 0 / 0 |

Both sessions reported capability readiness. A pending long poll at shutdown accounts for the started/completed difference. No removal events occurred in these two sessions; the initial live session separately observed one decoded removal. The [accepted evidence](artifacts/2026-11-03-session-burst-fix/live-accepted.jsonl) contains 267 records validated against the fixed key/type/enum whitelist. Its SHA-256 is `fe0159c759e7fa5a6c2e125849d61c4d2a939394cce75d8e49532c33a46fbb96`; the [summary](artifacts/2026-11-03-session-burst-fix/live-accepted-summary.json) records the tested build identity and final counters. The archived log matches the complete process log byte for byte.

This accepts the M2 session and UI foundation on this Windows host. The visible 3D scene remains the offline fixture. Live object geometry, broader region/protocol compatibility, actual IME/clipboard interaction, and live MFA/terms challenges are not established by this run. MFA/terms paths have synthetic coverage. The M0 matched-viewer baseline and performance-advantage gates remain open.

## Remembered login follow-up

The user subsequently requested remembered login before M3. The optional **Remember me** control saves one username/password pair only after online, restores masked fields at startup and after a successful logout, and removes the saved entry when unchecked. Login remains explicit. Editing an autofilled username clears its password. Failed or cancelled attempts do not overwrite a working saved login, and persistence failures remain visible in the existing status area. MFA codes, MFA hashes, session tokens and capability addresses never enter this store.

The implementation uses the current Windows user's generic Credential Manager entry `Prism.SecondLife.Login.v1`, with local-computer persistence. This follows the [Windows credential structure contract](https://learn.microsoft.com/en-us/windows/win32/api/wincred/ns-wincred-credentialw) and [CredRead ownership contract](https://learn.microsoft.com/en-us/windows/win32/api/wincred/nf-wincred-credreadw). Read blobs and owned temporary secrets are wiped on a best-effort basis; this does not guarantee erasure of all copies made by the UI or operating system. Only ordinary interactive runs construct this production store. Smoke tests and bounded renderer runs cannot access it.

The coordinator reviewed the storage boundary, account-edit handling, per-event online/offline processing, reload preservation, error reporting, and test isolation. An independent harness used a GUID-scoped synthetic Windows credential to check Unicode round trips, deletion, failed/cancelled attempt preservation, late online after cancellation, and account changes. It also directly seeded malformed UTF-8 and oversized credential blobs and verified that reads reject them. Its cleanup was confirmed by a missing-record read; no real account credential was read or written. The independent graphics-validation build passed the affected `login_storage` and `ui` tests (0.61 seconds), including masked startup/reload, keyboard checkbox actions, deletion errors, and the 200% DPI layout.

The final `build.bat --no-pause` passed all 18 Release tests (4.92 seconds). The coordinator verified that result and reran the independent graphics-validation UI test after the final verification-code cleanup (0.60 seconds). Verification-code fields clear on online, failure, offline, and challenge cancellation; the UI test exercises that cleanup. The normal `run.bat` executable has been rebuilt.

Session/protocol sources still match the accepted live checkpoint. The earlier live evidence remains tied to its archived executable; the remembered-login addition has synthetic and isolated Windows-storage coverage, without another live account sign-in. M3 has not started.
