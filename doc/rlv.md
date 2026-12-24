# RLV and RLVa

Scripted objects the agent owns give the viewer commands with `llOwnerSay("@...")`. Prism follows RLVa, because that is
what most people's viewers run and what scripts are tested on. What each command means is in
[rlv-reference.md](rlv-reference.md) and [rlva-reference.md](rlva-reference.md), both written from public documentation.
The second rests mostly on a site that was itself made by reading Firestorm's source: what commands do was taken from it,
no code. **No other viewer's source is read or copied for this feature.** The previous viewer (`E:\BoxxyViewer`) has no RLV.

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
| A forced sit | Accepted when it is asked: `@sit:<uuid>=force,unsit=n` and `...,sit=n` still sit. It ignores `sittp`, `fartouch` and `interact`, not `sit`, `unsit` or `standtp`, whoever holds them. An avatar or something out of the scene fails |
| `@sitground=force` while on an object | Stands up first and sits as soon as it has, for 5 s |
| `interact` and sitting | No object by hand; the ground still |
| A person's sit under `standtp` while seated | Stands up instead, and so goes back |
| `standtp`, and teleports from the seat | The way back stays until a teleport has arrived: one that fails or is refused changes nothing |
| When a seat was left (`standtp`, `@notify`'s `/unsat`) | At once when a stand was asked for, else after 1.5 s without it: at a region border it is gone for a moment |
| `@unsit=force` right after a sit on an object | Counts against that sit too: it is dropped, or stood up from when it comes through within 8 s. A later sit counts again |
| Places the person saved: landmarks, favourites, picks | `tplm`. Search, the map, the history and typed addresses go by distance |
| `@tpto` that a restriction stops | `ok` for the script, and nothing on screen (RLVa) |
| A teleport under way when what is held changes | Measured again when the region's place arrives, and stopped if it is now too far |
| Where a click counts from | The point clicked, also for what the menu then does to the whole object; without a click, the object's own place |
| A click on something barred | Swallowed: it neither reaches the object nor becomes something else, such as walking. What was held is let go for the script |
| An object the scene does not know | Counts as one in the world, out of reach |
| `edit` and Delete | What may not be edited may not be deleted either. Take asks only for reach and `interact` |
| `edit`, what counts | Everything that changes an object: contents, saving a script or note in it, materials, media, linking, dropping onto it |
| `buy` | Buying objects and contents, and paying objects; `pay` is for people |
| `allowidle` | Away, with its pose, after 30 minutes without input, counted from when it is held at the earliest; back at the next input, also when it was lifted before |
| `@setgroup` | One change in 60 s by all scripts. A group joined while it is held does not stay active: the one before comes back |
| `@setrot`, `@adjustheight` by a script | Turns the avatar at once, not while seated. The height is kept as the person's own, 3 m at most either way: it counts at once and is saved once, 3 s after the last change or at logout |
| Walking to a double-clicked place | Not restricted: it is walking |
| Logging in while `tploc` or `unsit` is held | The start location is still the person's choice |
| `((...))` under `sendchat`, `recvchat`, `redirchat` | Always passes, both pairs needed, blanks before and after it aside: it is how people safeword |
| `camdraw...` (RLV only) | Drawn as one more sphere round the head |
| Group chat under `sendim`, `recvim`, `startim` | A group is named by its id, its name or `allgroups`; the distance forms bar every group not excepted. A conference can be written to only if everyone in it can. What may not be read is dropped without a reply |
| A blocked object's commands | Ignored, and what it held is let go: blocking it is the person's choice |
| When an object is gone | Seen before: 10 s out of sight and silent. Never seen: 3 minutes after its last command. After a teleport or crossing, what is worn counts as never seen, since it can arrive late; a rezzed object does not |
| Chat that is dropped (`sendchat`, `recvchat`) | Leaves no `...`, neither for others nor in the history |
| What counts in the cuts under `sendchat` | Characters, `/me ` and the `/` included. The full stop goes too, and an emote with nothing left is dropped |
| A redirected line | Goes to at most 16 channels, each once, and does not show in the agent's own chat. A channel `sendchannel` closes stays closed |
| Typing in local chat | Shows to others only while what is typed would be heard as local chat, or on an open channel. Under `sendchat` and `redirchat` an emptied bar shows nothing |
| Dialog answers | Not held back by `sendchannel`. One on channel 0 is local chat and must pass `sendchat` and `redirchat` whole |
| `sendgesture` and trigger words | The word is then plain text. A gesture that plays ends |
| Objects' chat under `recvchat`, `recvemote` | Hidden, but not what the agent wears. An exception for the prim or for its owner lets it through; `recvchatfrom` and `recvemotefrom` look at the prim alone |
| A blocked IM one would write | Not sent, nor the fixed text in its place: the field is greyed, so nobody writes one |
| A blocked IM that arrives | Shows nothing; its sender is told, once a minute at most. Automatic replies are never answered |
| IMs from objects, group notices | Not covered by `recvim` |
| Distance forms and exceptions | An exception of any object lifts the distance for that person |
| `startim` and offers | A conversation that only an offer or a friend request made is not open yet: it can be answered, not written in |
| Questions by IM | `@version` and `@stopim` are answered. `@getblacklist`, `@list` and `@except` are ordinary IMs |
| Free text with a friend request | Left out when `sendim`, `startim` or `recvim` covers that person |
| Offers while the agent was offline | Never accepted by `accepttp` or `accepttprequest` |
| Teleport offers under `showloc` | To exceptions of `tplure`, and friends online who let the agent see them on the map (RLVa) |
| Whose requests `acceptpermission` grants | Only those of the agent's own objects that are not worn, for controls as for attaching (RLVa grants controls to any object). What is worn or sat on is granted by the region and never asks; a stranger's object that wants the movement keys is the person's to answer |
| `acceptpermission`, and an object the scene does not have yet | Its request waits for it up to 10 s, then is shown: one just rezzed often asks first |
| How much of a frame commands may take | 4 ms, one message at least; the rest waits in order. Switching RLV off drops what waits. An object with 512 messages waiting loses its next ones |
| `accepttprequest` | One offer to a person in 10 s; more requests in that time are dropped. A request that no offer could be sent for is shown |
| `denypermission` | Refuses a request that has controls or attaching in it, whole; any other is asked |
| Too many listeners | `@notify` is held 16 times by an object and 64 in all, and one message causes at most 1024 lines |
| #RLV: order of folders | By name, case ignored; "the first" is in that order, a folder before what is in it |
| #RLV: a leading `#RLV/`, a `\|` and after | Part of the path, so not found (RLVa) |
| `@findfolders:<a>;<separator>` | The separator works (RLV; for RLVa it is part of the text) |
| `~` folders in a path | By their whole name only (RLV) |
| No-mod items in a sub-folder | They count as the parent's in `.(<point>)` and `.(nostrip)` folders only (RLVa), whether no-mod or not. In `shoe (right foot)`, which RLV folds too, they are that folder's own |
| A `.(<point>)` folder with several objects | Not put on, but taken off and counted in the digits |
| Digits | Objects, clothing and body parts. Gestures do not count |
| Items lying directly in #RLV | Locked with all of #RLV and shared for `@sharedwear`, otherwise no outfit: no digit, path or "folder of" |
| Forced wearing by a path that is empty | Fails, and so does `@detachall:=force`: never all of #RLV |
| The point of an object | Its own name's, then its folder's; the folder's first when it is no-mod. With none it is added, also by a replacing command (RLV): what it would push off is unknown and could be locked |
| `+` folders | Everything in them and below them is added, also when a folder below is asked for |
| An item on at another point than its name says | Stays where it is and pushes nothing off |
| `nostrip` | Any case; also against being replaced by a forced wear |
| Links in #RLV | An item's link is the item. A folder's link is followed for wearing, taking off and locks, and left out of lists, paths, searches and digits |
| Folder locks by point or layer | The folders of what is worn there now (RLVa), for `@attachthis` too |
| A folder lock and an exception of one object for one folder | A lock on the path wins; one by point, layer or own folder gives way |
| An item in several folders of #RLV | Held when one of them is locked |
| Folder locks and the object that set them | They bind what it forces too; it lifts them first, as with `@detach=n` |
| Folders above a locked one | Not renamed, moved or deleted either: the lock's path would lead nowhere |
| An outfit or collection set that a folder lock reaches through a link | Not saved over, edited, renamed or deleted, also when it lies in the Trash: what it links to would be free. Its photo may change |
| `@getattach` | 56 digits, points 0 to 55. Neither reference says whether viewers go past 40 |
| Wearing locks and the object that set them | Bind its own forced commands too (RLVa), in the order of the message: `@clear,detachme=force` works |
| Forced wears | One change of the outfit for each message, and what comes while one is under way is put together. What is locked is left out, the rest goes on. Judged by the locks held when the message picked them |
| "The folder I am in" from an object not known as worn | Waits up to 30 s for it to arrive, as at login; fails at once for one that is rezzed |
| `@detachme=force` from something not worn | Fails |
| `@remoutfit:<body part>=force` | Succeeds and does nothing: a body part is only ever replaced |
| `@defaultwear` | Only Wear and Attach of single items. Folders, outfits and Attach To stay |
| A locked attachment that came off | Put back at the same point after 5 s, added, at most 3 times 20 s apart. Not when the lock is lifted meanwhile, RLV switched off or the person logged out. Its object's restrictions stand until then |
| A locked attachment that takes itself off each time, such as a box that unpacks when worn | After three times back it stays off, also at the next login, and what locks it and what it holds stay. The count is forgotten once it was on for a minute or the lock is gone |
| A forced change that came to nothing | Two seconds after nothing of it is under way any more, the same command is tried anew |
| After a teleport or a login | What was worn and does not show is waited for 30 s. Then, if it was locked, it is put back; scripts are not told of it |
| Something put on against a lock by a script or the region | Taken off at once, at most 3 times 8 s apart. What the outfit holds is not judged: the region puts it on at login |
| `sharedwear`, `unsharedwear`, `sharedunwear`, `unsharedunwear` and the inventory | While one is held nothing is moved into or out of #RLV |
| Giving, rezzing, dropping into an object | Refused for a no-copy item that a lock holds; a copy may go |
| Outfits, sets and folders with locked items | Worn as far as they may be; "Not allowed by an object you are wearing" is shown once |
| A person without #RLV | It is made once RLV is on and the avatar has arrived (RLVa) |
| The wait at login | Commands wait for #RLV and the outfit to load, at most 20 s |
| Folders offered as `#RLV/~a/b` | At most three deep, else kept as they came. Folders on the way are used again, the last is always new. Scripts are told once the server has moved it and what is in it is known; one not moved after 60 s is `/accepted_in_inv` |
| A camera's least distance or angle above its greatest | The greatest wins |
| `setcam_origindist...` "from the default focus point" | From where the camera rests behind the avatar (RLVa's own sum: centre, head offset, scaled eye offset) |
| A script's own camera limits | Hold what it forces too, or the camera would be pulled back a frame later |
| `setcam_unlock` | No Alt-click, pan, pivot, Zoom In or zoom of a camera away from the avatar. Turning the camera round the avatar stays: it steers walking |
| `setcam_focus` | Leaves mouselook. Refused while another object holds `setcam_unlock`. With distance 0 the camera stays where it is, or as far as it is when a direction is given. A target is at most 512 m from the camera |
| `setcam_focus`, `setcam_mode` of others under `setcam` | Work (NS) |
| What a script forced on the camera | Ends with `@setcam`, with the person's Reset in Camera Controls unless `setcam` is held, at a logout and with RLV |
| The person's zoom and script offsets | Offsets count from the usual distance; the zoom from before is back when they end |
| A free camera at a distance limit | A move that takes it no further out passes, since the head sways as the avatar stands. Any other that would leave the limits is not made |
| Photo mode and the pipe's `camera.set` | Closed and refused while anything of the camera's (its textures and silhouettes too), `setenv`, `showself`, `showselfhead`, `setoverlay` or `setsphere` is held |
| `getcam_zoom`, `getcam_zoommin`, `getcam_zoommax` (RLV only) | 60 degrees by the angle: `zoommax` goes with `fovmin`, as `camzoommax` does |
| A sky set without `setenv` | Lies over the person's own and is not saved. It ends when they choose an environment, with `daytime:-1`, at a teleport that goes back to the shared environment, at a logout and with RLV |
| What the person picks or changes over a script's sky | Takes the half it lacks (the sky of a water item), and Personal Lighting both, from what would be drawn without the script. Only New Sky and New Water in the editor begin from what is seen |
| `setenv` | What is set while it is held is dropped at its end, and what lay there before is back. The person's own environment is never touched. Time and sun pinned in the graphics settings do not turn a script's sky |
| Many `setenv_...` commands | In order, at most one change of the sky a frame, no blending |
| `setenv_daytime:0..1` | That moment of the parcel's or region's day, else of the default day, held still |
| `setenv_reset` (RLV) | As `daytime:-1` |
| `setenv_preset`, `setenv_daycycle` by name | Settings items of the inventory, by name in any case |
| `setenv` values out of range | Brought to the nearest a settings item may have |
| `getenv_` with an unknown name | An empty reply |
| `setdebug_renderresolutiondivisor` | Lasts as long as the object that forced it last is about, by the rule for restrictions. Also ends when that object is blocked, with the person's Reset in Camera Controls unless `setdebug` is held, at a logout and with RLV |
| `getdebug_restrainedloveforbidgivetorlv`, `...nosetenv` | Always 0: Prism has neither setting |
| Stand-in names | One of Prism's own 32 phrases, by a hash of the person's id: the same after a relog, and two people may share one. Display name, username and "First Last" are looked for, whole and in any case, accented letters too. One character alone, or a name without a letter or digit, is no name |
| Names of people and places in an address (`http`, `https`, `secondlife`) | Stay, also where the address shows, so that it opens what it opened; the label of a link is read. A link to a hidden place goes whole |
| Lists of people from anywhere (friends, conversations, groups, owners, blocked) | Hide only those who have been around, or spoken, since the restriction came. Tags, the radar and the speaker of a chat line always |
| Searching for a resident by name | Shows the names found: a stand-in there would tell that the person is around |
| A person with a stand-in | No profile, message, friend request or favorite from the avatar menu and the radar; no friend or VIP mark, picture or distance, and no tag where only friends have one. Zoom In, Block, Worn Attachments and Reset Skeleton stay. Paying shows the stand-in |
| `llOwnerSay` under `shownames`, `showloc` | Filtered like any text of an object (RLVa) |
| `shownearby` | Empties the radar, the Nearby part of Share and the distances in Friends |
| Regions and parcels hidden under `showloc` | Where the agent is and has been since, the last 1024, and as many of the regions the world map has read, none once it has read more than 2048. A position said after the name goes with it, a link to such a place whole |
| Windows under `showloc` | Teleport history, landmarks and new picks are closed. The world map stays, without names, place card or SLURL. About Land opens only for the parcel's or region's owner |
| Somebody or somewhere new under `shownames`, `showloc` | Looked for in what is on screen already every 2 s. Chat, notifications, a script's dialog and a profile are drawn again only when one of them reads otherwise. Open menus stay, but one about a person whose name has just been hidden or shown |
| What is kept of a hidden place | Nothing: arrivals are not put in the teleport history, and the login card is saved without the place |
| `viewnote`, `viewscript`, `viewtexture` | Close what is open too, by rule 4 below (RLV leaves it), but not an editor with unsaved changes. Textures are those of the inventory: profile pictures and the preview of an upload stay |
| `showinv` | Also closes Outfits, item properties, Share and Compare. The texture picker in Build and other editors stays (RLVa) |
| Spheres: order | Oldest first, `camdraw...` last. Each works on what the one before left |
| Spheres: colours, pixels, sky | Mixed as the picture is displayed, so 0.5 of black halves it. Pixels are the window's, also with upscaling. The sky is infinitely far |
| Spheres: glass and hair | A layer in front counts only once it hides at least 0.8 of what is behind, so a pane held before the eyes does not look past a blindfold. Where `--no-oit` keeps no layers, only what is solid counts |
| Spheres: blur | Weights 4, 3, 2, 1 at 0 to 3 steps. In mode 2 the kernel's size is its whole width, at most 127 |
| Spheres: chroma, pixelate | A positive vertical shift is downwards. Pixelate is on wherever its strength is not 0 |
| Spheres: values | The whole field must be a number, within a million either way. `origin` and `distextend` outside their list fail; a `mode` there is none of is kept and shows nothing |
| Spheres: `tween` | Evenly, from where the value is, for resets too; negative is 0, at most a day |
| `setsphere_...`, `setoverlay_...` without the sphere or overlay | Fail |
| `camdraw...` of several objects | Largest `min` (at least 0.4 m) and `alphamin`, smallest `max` and `alphamax`, colours multiplied |
| `camdraw...` rising | Only with both distances and two different alphas, as 40 stacked shells do: 1 - exp(-20 t^2). Otherwise one shell, at `max`, or at `min` when that is all there is or the alphas are equal. No distance: nothing |
| What `camdraw...` hides | Also takes away name tags, hover text, outlines, build lines, clicks and Show Transparent beyond its first shell. A click counts where it lands: what is in the dark is not found, and hides what is behind it |
| `camdrawmin` and the camera | Never further from the head than 0.75 of it (RLV). `setcam_origindist...` then gives way, as it does to equal head distances |
| `setoverlay` of several objects | One linkset's is shown, the one shown already stays. Lowest link on top, at most the top 8 |
| `setoverlay_touch` | Stops a click, a menu and the hand cursor where the overlay's picture is at least half solid, over the world only: HUDs and windows work. Turning the camera with the right button works |
| `setoverlay_tween` | An alpha or tint that cannot be read is skipped; without a time it fails; a time of 0 or less is at once |
| `setcam_textures` | The base texture of faces in the world. Face colours, placing, glow and other maps stay, cut-outs become whole. White until the texture is there, or when it never comes. Terrain, water, avatars and what they wear keep theirs; Animesh that nobody wears does not. The oldest restriction's texture counts |
| `setcam_textures` that blinks | On at once, off once it has been lifted for 1 s, and one texture for another 1 s after the last change at the earliest: each remakes every face. A logout and switching RLV off end it at once |
| `setcam_avdist` | The largest distance. Black, but in the haze like all else. Animesh worn by others too, but not the agent's own nor Animesh that nobody wears |
| `showself`, `showselfhead` | Not drawn, nor mirrored; the shadow stays. `showself` takes worn Animesh along |
| `viewwireframe` | Accepted: Prism has no wireframe |
| A texture for the overlay that is not there | Nothing is shown and nothing is stopped until it arrives |
| The agent pipe (`ui_click`, `ui_type`) | Refuses the RLV setting and the Restrictions window, always: whether scripts may restrict them is the person's to say. All else is as before RLV |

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
| `src/rlv_view.h`, `rlv_view.cpp` | Camera limits and offsets, the scripted sky, debug settings | `prism` |
| `src/rlv_vision.h`, `rlv_vision.cpp` | Spheres, overlay, `camdraw...`, plain textures, silhouettes, the own avatar: what is held, as one frame's plain values | `prism` |
| `src/rlv_vision_frame.h` | Those values (`VisionFrame`), all the renderer is told | `prism` |
| `src/renderer_rlv.cpp`, `shaders/rlv_vision.hlsl` | Their passes. Made on first use, let go 600 frames after the last | `prism` |
| `src/ui_rlv_view.cpp` | `Ui`'s part of rlv_view: photo mode, environment and camera controls closed and greyed | `prism` |
| `src/ui_rlv.cpp` | `Ui`'s part: feeding commands, the setting, the Restrictions window | `prism` |
| `src/ui_rlv_chat.cpp` | `Ui`'s part of the chat and IM rules | `prism` |
| `src/ui_rlv_names.cpp` | `Ui`'s part of names, places and closed windows: `person_name`, `listed_name`, `readable`, `refuse_rlv` | `prism` |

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
