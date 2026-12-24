# Group chat

A group's own chat and conferences (a few people, no group) are both Second Life chat *sessions*. A group's session has
the group's id; a conference gets a new id from the server when it starts.

`src/group_chat.*` reads and writes the messages, `src/session.cpp` sends them (`start_group_chat`, `start_conference`,
`say_group_chat`, `leave_group_chat`, `request_group_chat`, `poll_group_chat`), `src/ui_group_chat.cpp` is the window and
the dock's chiclets, and `src/ui_people_list.cpp` the list of people, shared with Chat History's nearby column.

## Protocol

| What | How |
| --- | --- |
| Start a group's chat | Instant message, dialog 15, to and id = the group |
| Start a conference | `ChatSessionRequest` `start conference` with a temporary id; dialog 16 where the capability is missing or answers 400 |
| Started | `ChatterBoxSessionStartReply`: the real id, who is there |
| Say | Instant message, dialog 17, id = the session. The server sends it back to the sender too, and that is what shows it |
| Leave | Dialog 18, when the window is closed (minimizing keeps it) |
| Invited | `ChatterBoxInvitation` with the first message; answered at once with `accept invitation`, whose reply lists who is there |
| Who comes and goes | `ChatterBoxSessionAgentListUpdates` |
| Earlier messages | `fetch history`, once, when it has started |
| Add someone | `invite`, conferences only |
| A moderator's mute | `mute update` |
| Errors, and the server ending it | `ChatterBoxSessionEventReply`, `ForceCloseChatterBoxSession` |

When a group's chat lists nobody but you five seconds after it started, the members who are online are taken from the
group's own member list, 500 at most.

A conference started by someone you blocked is left at once. What blocked people say in a group is dropped.

**Mute Group DMs** on a group's page is Prism's own, kept per account (`groups.muted_chats`); the reference viewer can
only block a whole group. The session layer drops everything of a muted group's chat before the interface sees it, and
leaves the chat (dialog 18) instead of accepting the invitation. The group's Chat button is off while it is muted.

## Not done

- Voice calls in a group or conference. The voice slider and marks are for people in the region's voice.
- Saved history, translation and link previews, which direct messages have.
- "Is typing", which the grid does not carry for sessions.

## Checking

`dev_run group_chat_sample` opens a group and a conference with made-up people, two of them in voice, without a login.
The protocol needs a login and has not been run against the grid.
