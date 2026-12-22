# RLV: checking it in-world

Nothing in this feature has run with a login yet. Do this on your own land or a quiet sandbox, with a second account or a
friend for the steps marked **(two)**. Switch on Settings > General > RLV first. `prism.exe --rlv-log` puts every command
and its result in the log.

## The test object

Put this script in a prim, wear it, and type commands on channel 77 without the `@`: `/77 detach=n`, `/77 clear`. Answers to
queries on channel 5 are repeated in chat: `/77 getstatus=5`.

```lsl
default {
    state_entry() { llListen(77, "", llGetOwner(), ""); llListen(5, "", llGetOwner(), ""); }
    attach(key id) { if (id) llResetScript(); }
    changed(integer c) { if (c & CHANGED_OWNER) llResetScript(); }
    listen(integer channel, string name, key id, string text) {
        if (channel == 5) llOwnerSay("answer: " + text);
        else if (text == "off") llRequestPermissions(llGetOwner(), PERMISSION_ATTACH);
        else llOwnerSay("@" + text);
    }
    run_time_permissions(integer p) { if (p & PERMISSION_ATTACH) llDetachFromAvatar(); }
}
```

`/77 off` makes the object take itself off, as a script would.

## First: these decide whether it can be released

1. **Off is off.** With RLV off, `/77 detach=n` shows as ordinary chat, and everything works as before.
2. **Versions.** `/77 versionnew=5` answers `RestrainedLove viewer v3.4.3 (RLVa 2.4.2; Prism ...)`.
3. **Lock.** `/77 detach=n`: it can't be taken off from any menu, and changing outfit leaves it on while the rest changes.
4. **It comes back.** Still locked, `/77 off`: it returns to the same place after about 5 seconds.
5. **Relog and travel** with it locked: still worn, still locked; teleport, and walk over a region border.
6. **The way out.** While it is locked: Me > Restrictions lists it; switching RLV off frees everything at once; log out and
   quit work.
7. **Seat.** Sit on something, `/77 unsit=n`: no Stand Up, Stop Animations keeps you seated. Cross a border in a vehicle.
   `/77 unsit=y` lets you up.
8. **Shared folder.** Make `#RLV/Test` with a few clothes and an attachment. `/77 attach:test=force` puts them on in one go,
   `/77 detach:test=force` takes them off, `/77 getinvworn=5` answers.
9. **Gag (two).** `/77 sendchat=n`: the other sees nothing you type but short emotes and `((text))`.
10. **A real collar or HUD** that uses RLV: lock, unlock, leash, its outfit browser.

## Then

11. **Hearing (two).** `recvchat=n`, `recvim=n`: nothing arrives, also not in the chat history; the sender of an IM gets one answer.
12. **Names (two).** `shownames=n`: tag, radar, minimap, chat and an open IM show the same stand-in. Type in a script's text
    box while people arrive: what you type stays in it.
13. **Place.** `showloc=n`: the location bar, map, landmarks and About Land don't tell where you are.
14. **Teleports (two).** `tploc=n` stops the map, not landmarks; `tplm=n` stops those; `tplure=n` stops offers.
    `tpto:<Region>/128/128/30=force` takes you there.
15. **Touch and build.** `fartouch:3=n`, `touchall=n`, `edit=n`, `rez=n`: cursor, menus and clicks agree.
16. **Camera.** `setcam_avdistmax:3=n`: wheel and Alt-drag stop at 3 m without jitter; after `=y` one notch is one notch.
17. **Sky.** `setenv=n`, `setenv_daytime:0=force`, teleport, `setenv=y`: your own sky is back, also after a relog.
18. **Blindfold.** `setsphere=n,setsphere_distmin:2=force,setsphere_distmax:5=force`: dark beyond; with DLSS and frame
    generation no flicker. `clear` ends it.
19. **Animesh.** Wear an Animesh tail: `showself=n` hides it with you.
20. **Permissions.** `acceptpermission=add`: your own rezzed object may attach without asking; a stranger's **(two)** still asks.
