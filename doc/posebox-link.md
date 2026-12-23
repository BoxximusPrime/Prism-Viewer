# poseBOX live link

poseBOX (`E:\Poser`, `release\poseBOX-0.0.3\poseBOX.exe`) is the animation editor made beside the old viewer. Its **Prism link** shows the pose being edited, played or scrubbed there on your avatar here. Only you see it; nothing is uploaded.

1. Log in. In poseBOX's **Animate** workspace choose **Prism link > Connect to Prism**.
2. Prism asks, with a six-digit code. Accept if it is the code poseBOX shows.
3. While it lasts, **poseBOX live** shows at the top of the screen. You can walk, fly and turn as usual; the avatar keeps poseBOX's pose instead of its walk.
4. Stop with **Stop** beside it, **Me > Stop poseBOX link**, or **Disconnect** in poseBOX.

A teleport, a logout, a change of avatar skeleton, or ten seconds of silence also ends it, and the avatar goes back to its animations. Every connection is asked about.

## How it works

`src/posebox_link.cpp` is the old viewer's protocol (`llposerlink.cpp`), so one poseBOX works with both viewers. The pose goes through Pose studio (`pose::Studio::start(true)`, `apply_link`), which holds the avatar in it as it does a pose of your own. During a link the Pose studio window shows the bones as they are and can save the pose to a file, but its editing controls and the handles in the world are off. Closing the window leaves the link running.

TCP on `127.0.0.1:17635`, open only while the avatar is in-world. Another viewer that has the port keeps it; Prism tries again every five seconds. Lines end in `\n`:

| poseBOX | Prism |
| --- | --- |
| `POSER-LINK 2 123456` | `WAIT`, then `READY` once accepted or `REJECT` |
| `POSE <count> <joint> <x> <y> <z> <w> <0, or 1 px py pz> ...` | `OK` |
| | `BUSY` (already posing or linked), `STOP`, `ERROR` |

Rotations and positions are the joint's own in its parent, as in an `.anim`. A joint sent without a position keeps the one the avatar had when the link began. A line with an unknown or repeated joint, a number that is not finite, a rotation that is not a unit or a position beyond 5 m changes nothing and ends the link. Version 1 has no positions.

## Checking it offline

`python tools/posebox_link_check.py` speaks poseBOX's side to a viewer opened offline (`--world-replay fixtures\avatar.events --fps-hud --agent-control`, then `dev_run posebox_link_offline`, which passes the first avatar off as yours). `dev_run posebox_link_accept` answers the question; it works only offline.
