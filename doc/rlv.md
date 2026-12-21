# RLV and RLVa

Scripted objects the agent owns give the viewer commands with `llOwnerSay("@...")`. Prism follows RLVa, because that is
what most people's viewers run and what scripts are tested on. What each command means is in
[rlv-reference.md](rlv-reference.md) and [rlva-reference.md](rlva-reference.md), both written from public documentation.
**No other viewer's source is read or copied for this feature.** The previous viewer (`E:\BoxxyViewer`) has no RLV.

Off by default: Settings > General > RLV. While it is off, commands are ordinary chat and nothing answers, so scripts
see a viewer without RLV. Switching it off drops every restriction at once.

## Decisions

Where the sources disagree. "RLVa wins" is the rule; these are the cases that needed a choice.

| Question | Prism |
|---|---|
| Version replies | `RestrainedLove viewer v3.4.3 (RLVa 2.4.2; Prism <version>)`, `3040300`. Scripts look for `(RLVa` and the number |
| `@versionnum:impl` | `2040200`: RLVa 2.4.2 and 00 for the viewer, since no list of those ids is public |
| `=` inside an option | The parameter begins at the last `=`; for `@clear`, at the first |
| Blanks | Never trimmed, also at the end of a message: `@fly=n ` fails. A line that is only `@` is chat |
| A comma in an option | Always ends the command, so `@getstatus;,=5` (an example in RLVa's notes) is two bad commands |
| What `@notify` reports | RLVa: also adds that failed or were held already, and removals of what was not held; one line for a clear. An object that is gone is reported as each of its restrictions lifted with `=y` (RLV) |
| `camzoommin`, `camzoommax` | The wiki: `camzoommax:m` is a smallest view angle of 60 degrees / m, `camzoommin:m` a largest |
| Forced mouselook | Never held. `setcam_mode:mouselook=force` enters it once and the person can leave: Prism's mouselook takes every click, so holding someone there would lock them out of their own interface |
| `adjustheight` | One value: centimetres. More: `(reference - own pelvis to foot) * factor + offset`, metres |
| `recvim:20` and its kin | Only from 20 m or more. `0;20` is "within 20 m". Read as an id, then as numbers (`20m` is 20), then as a group's name, so a name that begins with a number is a distance |
| `sendchannel_except:5=n` alone | Blocks channel 5 |
| `setoverlay_touch` | A restriction |
| Name tags under `shownames` | Drawn, with a stand-in name. The agent's own name stays |
| Spheres | At most six |
| Replies on a negative channel | Sent, cut to 254 bytes (RLV; RLVa refuses them) |
| `tploc` | Leaves teleports under 256 m to `tplocal` and `sittp` |
| `tprequest` | Blocks sending and receiving |
| Emotes under `sendchat` | Cut to 20 characters; `/` lines to 7 characters or none |
| `standtp` given while seated | Records nothing (RLVa) |
| `((...))` under `sendchat`, `recvchat`, `redirchat` | Always passes, both pairs needed: it is how people safeword |
| `camdraw...` (RLV only) | Drawn as one more sphere round the head |
| Group forms by name, `allgroups` | Prism has no group chat: accepted, nothing to act on |
| A blocked object's commands | Ignored, and what it held is let go: blocking it is the person's choice |
| When an object is gone | Seen before: 10 s out of sight and silent. Never seen: 3 minutes after its last command. After a teleport or crossing, what is worn counts as never seen, since it can arrive late; a rezzed object does not |
| Too many listeners | `@notify` is held 16 times by an object and 64 in all, and one message causes at most 1024 lines |

## Shape

| File | Does | Library |
|---|---|---|
| `src/rlv.h`, `rlv.cpp` | The engine: parsing, what is held, exceptions, queries of its own, notify, objects gone | `prism_session_xml` |
| `src/rlv_script.h`, `rlv_script.cpp` | Commands without a login: `--rlv-script`, the pipe's `rlv.command` | `prism_session_xml` |
| `src/rlv_parts.h`, `rlv_parts.cpp` | Makes every part below and registers it, in one place | `prism` |
| `src/rlv_chat.h`, `rlv_chat.cpp` | Pure rules for chat and IM text and who may be heard | `prism_session_xml` |
| `src/rlv_shared.h`, `rlv_shared.cpp` | The `#RLV` tree: paths, worn digits, folder locks, choosing a point | `prism_session_xml` |
| `src/rlv_wardrobe.h`, `rlv_wardrobe.cpp` | Locks and forced wearing, over InventoryManager | `prism` |
| `src/rlv_world.h`, `rlv_world.cpp` | Sit, touch, teleport, edit, rez, pay, movement, group | `prism` |
| `src/rlv_names.h`, `rlv_names.cpp` | Stand-in names, hidden places, filtering text | `prism` |
| `src/rlv_view.h`, `rlv_view.cpp` | Camera limits, sky, spheres, overlay, debug settings | `prism` |
| `src/ui_rlv.cpp` | `Ui`'s part: feeding commands, the setting, the Restrictions window | `prism` |
| `src/ui_rlv_chat.cpp` | `Ui`'s part of the chat and IM rules | `prism` |

One `rlv::Engine`, owned by `main.cpp` beside the session and declared before it and the `Ui`. Every part registers its
queries and forced actions with it once at start.

## Rules every part keeps

1. **Main thread only.** Session's public methods are called from the main thread, so a gate there may ask the engine,
   before it takes `mutex_`. Circuit callbacks, the world worker and the renderer never ask: they are handed values.
   Never call the engine with `Session::mutex_` or `Inventory::mutex_` held.
2. **Enforce where the action leaves the viewer**, then also grey or hide the control. A control alone is not a gate:
   shortcuts, links, the agent pipe and callbacks that fire later come in behind it. What waits in a queue is checked
   again when it is sent.
3. **A forced action goes through the same gate**, inside `rlv::Engine::Acting` for the object that asked. No second
   path, no bypass argument. Something done later keeps the object's id and acts again then.
4. **A new restriction takes effect at once** on what is already open or under way: windows close, a held touch ends, a
   seat waiting to be sent is dropped, chat is drawn again.
5. **Nothing held costs nothing.** `held()` is a counter test. No list walks per name, per object or per frame when the
   behaviour is not held, no allocation, and no new wait on the inventory mutex.
6. **Off means off.** With the setting off, Prism behaves exactly as it did before this feature.
7. **Never trap the person.** Logging out, quitting, Settings, the Restrictions window and switching RLV off always work.
8. **Text from scripts is not trusted.** Lengths, numbers (finite, in range), ids and counts are bounded; nothing a script
   sends may end the connection, grow without limit or crash.

## Checking it offline

`prism.exe --test-scene shadows --rlv-script <file>` runs a file of commands through the engine and prints each reply and
change; the pipe has `rlv.command` and `rlv.state` for the same. Both refuse when a session is online, so nothing can
forge an object's commands in a logged-in viewer. `fixtures/rlv/` holds the scripts, with the output expected. The script
language is described in `src/rlv_script.h`. What is printed between the `====` lines is to be the same as the
`.expected.txt` beside the script, which is written from the references, never copied from a run:

```
prism.exe --test-scene shadows --hidden --frames 3000 --rlv-script fixtures/rlv/core.txt > out.txt
```

In a session, `--rlv-log` puts each command and its result in the log.
