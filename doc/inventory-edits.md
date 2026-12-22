# Inventory and outfit edits: shown first, confirmed after

Edits made in the Inventory and Outfits windows change what is shown the moment they are made. They then go to the
server in the background. If the server refuses one, it is undone, the folders it touched are fetched again, and the
window says why. Wearing (attachments, clothing, tattoo layers) is not part of this: it still waits for the server and
shows the pending spinner (`InventoryManager`).

Code: `src/inventory_edits.cpp` (the queue), the entry points in `src/inventory.cpp` (`move`, `copy`, `link`, `rename`,
`set_properties`, `purge`, `empty_trash`, `create_folder`, `create_item`, `toggle_favorites`, `edit_outfit`), and the
fetch thread's merge in `Inventory::run`.

## How it works

- **Edits and steps.** Each edit (`Inventory::Op`) is a list of steps (`Change`). A step is one change to one entry:
  a parent, name, description, thumbnail, favorite flag, permissions, or an entry removed or added. Each step records
  the value before and after, and is applied to the model when the edit is made.
- **Order.** Edits go to the server strictly in the order made, one at a time. The next edit goes out only once the one
  before has been confirmed or undone. Moves, copies and new items go over the circuit (`take_move`, `take_request`);
  everything else is an AIS request on the inventory thread.
- **Held folders.** Every folder an edit touches is held until the edit is finished (`Op::folders`). While a folder is
  held, a fetch of it is set aside, because it may come from before the server had the edit. Once nothing holds the
  folder it is fetched again (`deferred_`, `release_locked`). A moved folder is held too: fetched mid-move, the server
  would still name the parent it left.
- **Confirmation.** When the server has taken an edit, its folders are fetched again (`enter_verify_locked`), and only
  fetches started after that point count. A move is confirmed once its entries show in the folder they went to and are
  gone from the ones they left. A copy or new item is confirmed once the item the region reported (by callback) is in
  its folder. An AIS request confirms itself by succeeding. After four fetches that don't show the change, a move or
  copy counts as failed.
- **Undo.** A step is put back only if the entry still shows that step's value, so a later edit to the same entry is
  kept. A failed edit's steps are undone newest first, and its folders are then fetched to match the server.
- **What a failure takes with it.** Some later edits are undone and dropped along with a failed edit:
  - an edit that acts on a folder the failed edit was making (`Op::uses`);
  - a permanent deletion whose subject was moved by the failed edit: the target itself, a folder between it and Trash,
    or a folder inside a deleted folder (`Op::watch`). This means nothing is purged that the user only saw in Trash
    because of a move the server never made, or after restoring something from Trash that never left it on the server.

  The window shows one message: the failed edit's reason, plus how many later edits were undone with it.
- **New folders and outfits.** These appear at once under an id made here. When the server answers with its id,
  `rekey_locked` swaps the made-up id for the real one everywhere: model, selection, open folders, and the edits still
  waiting. Edits on a new folder wait their turn and go out with the real id. `Inventory::resolve` maps old ids for the
  UI.
- **Placeholders.** New items, copies and links show as placeholder entries that can't be edited. The next fetch of
  their folder after the edit succeeds replaces them with the server's entries.
- **Race with the merge.** The merge lets go of the lock every 256 items. If an edit is made during one of those
  pauses, every pending edit is applied again once the merge is done, and that folder is fetched again. If the folder
  itself was deleted during a pause, the merge stops.
- **Cache.** The cache is not written while any edit is pending, and never includes placeholders. Otherwise a failed
  edit could come back at the next login, since its folders' versions would not have changed.

## Outfits window

`edit_outfit` works out the steps the same way `ao::edit_inventory` will apply them:

- links rewritten for Save changes, Edit outfit and Save set;
- original items moved out to their system folder;
- folder links dropped;
- new outfit, category and set folders created as placeholders.

If it can't work out the steps (the outfit or Current Outfit is not fully loaded), it refuses with a reason rather
than sending blind. `outfit_set_base` and `collection_initialize` change nothing on screen; they keep `outfit_busy()`
true, which still holds back wearing as before. Edits are only held back while a wear is in progress.

Save as shows the new outfit at once and queues `outfit_set_base` on it behind the save. A deleted collection category
or set leaves the saved collection state (`PrismCollectionsState`) only once the server has deleted it
(`Ui::outfit_follow_ups_`). Outfits and sets that exist only here can't be worn until the server has them, because the
outfit link and the collection state need the server's id.

## AO window

`edit_ao` plans the same way (`plan_ao_locked`). Imports, the notecard export and setting up `#AO` are the exception:
they show nothing until they are done, one at a time (`ao_busy()`). A failure is told in the AO window
(`poll_ao_result()`), not the Inventory window.

- **AIS does not move folders.** `PATCH /category/<id>` with a `parent_id` answers 400. Whatever goes to Trash (a set,
  group or track, an outfit, a collection category or set) goes as a circuit move, as in the Inventory window.
- So an ungroup is two edits: AIS links the animations into the state's list, then the group's folder moves to Trash.
  The second (`Op::follows`) is dropped without a word of its own when the first fails.
- A link made here has no server id until its folder is fetched, and AIS does not say which link is which. The edit
  carries each link's target (`ao::Edit::links`) and the server's link is found by that; `resolve()` then gives the new id.
- An edit refused half way leaves what the server has: perhaps an animation both in a new group and in the list, never
  one lost.
- AO edits do not fetch My Inventory, which took 1.3-2.2 s each time in a large account.

## Not checked on a live grid yet (2026-11-19)

- That a fetch right after a region acknowledges `MoveInventoryItem` shows the move within four tries.
- That AIS fetches right after a PATCH or POST show the change. If they don't, the fetch's version wins and the edit
  appears to revert.
- Undo after a failure: forcing one (for example, renaming in a region without AIS) should show the old state and a
  notice.
- The Outfits window emulation of server link rewrites, against outfits that hold original items or folder links.
- (2026-12-22) AO window edits, and deleting outfits and collection sets by a circuit move: checked against a fake AIS server
  only.
