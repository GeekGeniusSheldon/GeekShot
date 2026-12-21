# Save slots (`system/save-slots`)

Multiple manual saves and a set number of autosaves, picked or overwritten in the game's own save list. A
core feature on the mod architecture: a built-in Rust mod ([system mods](../../../docs/modding/system-mods.md#built-in-rust-mods)),
on for everyone, whose sites change the game's outcome on its worker threads and call the game's own functions, which no
script may. A player who keeps one save sees nothing change.

## What the player sees

- **Pause > System tab** shows **X Save as New** (Space on the keyboard) when the safety check passes, no event is active and a manual slot is available. X opens the game’s own confirmation for a free slot. If the game refuses the shortcut, the next ordinary Save still uses the usual manual save or list.
- **Pause > Save** with none or one manual save is the game's own: the confirm, the one save overwritten. With two or
  more it opens the save list: the manual saves, newest first, the cursor on the newest. Its prompts are the System
  tab's, in its order: **A Select** on a save, **B Back**, **X Save as New** while a new save has a slot. A and X open the
  game's own confirm in the list's place, as Save does with one save: the card of the game as it is now, its Save and
  Back, the game's own saving; it saves over the picked save (A) or into a new slot (X, titled "Save as New"). Back
  there returns to the list.
- **Continue and Load** list the saves that exist, never fewer than the game's 6 places (a game with few saves looks as
  it shipped). The list's background stays in place while the cards scroll.
- **Autosaves** rotate through their count, the oldest replaced, as the game's own rules choose (the same-hour window,
  the same-place rule); a manual save is never an autosave's to take. Lowering the count keeps the autosaves already
  made: new ones replace the oldest of them; nothing of a player's is ever deleted.

One row in the Insert menu's Gameplay tab:

| Setting | Key (`longshot_options.ini`) | Default | What |
|---|---|---|---|
| Autosaves to keep | `save_autosaves` | 6 | How many autosaves the game keeps before it replaces the oldest (1 to 40). Applies after a restart |

**Slots and folders.** Each quest has 50 slots. Past the game's 6 the two quests take turns, so neither writes the
other's folders: normal `slot_12, 14, 16 ... 98`, Master Quest `slot_13, 15, 17 ... 99` (`src/files.rs`; the
developer's [saves reference](../../../docs/dev/reference/saves.md#the-files)). The run is decided as the game boots
(its caption manager is sized then, before any mod starts): the mod loads in that run, or the game is its own
(switched off in the Mods tab, Built in > Save slots).

**Caption heaps (#3509).** The game makes each slot's caption heap (its picture and text) out of one parent it sized
for its own 12 records, so only the first 13 records made have one, and a save in any other record was drawn as a blank
card that could not be loaded. The mod now makes the missing heaps itself: the game's own create runs first, and when
it returns nothing the heap is made one level up, in ModuleSystem. Normal gets one for every record at boot (37 more,
30 MiB); Master Quest gets its first 13 records, as many as the game gives Normal, so a fresh Master Quest game has
room for 13 saves too (10 more than the game's three, about 8.1 MiB), and each record whose slot holds a save on disk at
boot, and one for each record a save made in play loads into. A save already in such a
record draws and loads again at the next boot, nothing in its files changes (the log says how many heaps were made, the
saves found on disk and the room left).

**The cap stays.** The extra heaps are made only while ModuleSystem keeps a reserve. At the records' creation that is
596 MiB: the room the game's module heaps and render-target pool take *after* the records (about 581 MiB at 7680x2160)
and a margin. The saves come first: the mod reads which slots of each quest hold a save (the mounted account,
as the title skip does), and an unused record gets its heap only while the room for the records ahead of it is
kept too (the saves' records made after it, and for a normal record also Master Quest's free ones, which are all made
after the normal loop), so empty normal slots never take the room of a Master Quest save or of its first 13 free
records. The picture step's site runs
once the game's room is taken (about 10 s in), so there only a 16 MiB margin is kept. 7680 x 2160 is the largest
picture the game's output takes (`HOS_WIDE_MAX_PX` is held to it). There a profile with no
Master Quest save asks for 50 extras (40.6 MiB) and 49 fit with the reserve intact: the order is the saves' records,
then Master Quest's first 13 and normal's first 13, then normal's unused records past 13 last, so the last unused
normal record is refused (normal 49 of its 50 records heaped), a fresh Master Quest game still has room for 13 saves
at that picture, and play keeps about 15 MiB. Past that the
extras stop at the reserve, normal's unused records past 13 first, which the log says ("an extra caption heap was refused at boot"). A
save made in play into a record without a heap gets one at the load site while its 16 MiB margin holds (none at 7680 x
2160 once the boot's extras are made; Save as New goes only into a record with one); past that it loads as a blank card,
which the log says too ("a save's caption heap was refused as it loaded").

The picture workers serialize the heap check, reserve check, creation and publication. A waiting worker
gives up its virtual core. Unrelated ModuleSystem allocations can still change the available space.

Save as New goes only into a record with a heap; when none is left, it does what it does with every slot held (no X
prompt, the ordinary Save). The Save's list offers only the saves in records with a heap, and the choosers go by the
same records, wherever their slot numbers are (Master Quest's are its free ones and its saves'): an ordinary Save
goes over the save the list shows, and a new save takes a slot no save holds, refreshed into an unused record with a
heap. Save as New leaves the autosaves as many of those records as are kept (with 13 heaps, at least one manual save: with 6
autosaves, 7 manual saves; with 12 or more, one). The autosaves in turn leave one of them for a manual save, so a game
played on autosaves alone still has a slot with a heap for its first Save. An autosave that cannot use those records
can use an empty overflow slot. Refresh preserves the last manual heap by assigning free heaps to the lowest
unheld slot numbers, just like the chooser. Overflow autosaves count toward the limit. Once full, only an
eligible autosave rotates. An ordinary Save with every visible record occupied by autosaves can use an empty
overflow slot. If none remains it leaves hidden manual saves intact. Lowering the number of autosaves later does not give Save as New their
slots back: the autosaves already made stay where they are. With every record of a quest heaped (normal, below the
largest output) none of this limits anything: every slot is the choosers'.

## How

| Part | Where |
|---|---|
| The run (the mod's slots or the game's, the autosaves kept), fixed as the game boots | [`src/config.rs`](src/config.rs) |
| The caption manager for N slots, the choosers' glue, the refresh after a save, the cards re-armed | [`src/slots.rs`](src/slots.rs) |
| The two choosers, pure, the game's answer at 6 slots (its tests compare them with a model of the game's functions over named and 200,000 random cases) | [`src/choose.rs`](src/choose.rs) |
| The save list in place of the confirm | [`src/menu.rs`](src/menu.rs) |
| The list's background kept in place as the cards scroll | [`src/pin.rs`](src/pin.rs) |
| Save as New on the pause menu's System tab: its prompt, X | [`src/newsave.rs`](src/newsave.rs) |
| Which folder each slot is | [`src/files.rs`](src/files.rs) |
| Power menu slot checks | [`src/slots/power.rs`](src/slots/power.rs) |
| What runs at each site | [`src/hooks.rs`](src/hooks.rs) |
| The build's fields, hashes and numbers | [`src/layout.rs`](src/layout.rs) |

The caption manager is made as the game boots, before any mod starts. Its two sites and the two that give its records
a caption heap are engine callbacks (installed at the game side's start, `longshot-game`'s `NATIVE_ENGINE`): the
manager's read the autosave count from the options file as the game side read it
(`api::settings::options::early_line`) and only when the loader's scan loads the mod in this run
(`api::system::loads_at_start`). The three folder sites are engine callbacks for the same reason: the game names its
files from its boot on. The choosers and caption refresh also run as engine callbacks. Even with the default slot count, the autosave chooser checks power menu requests so the game cannot overwrite a second manual save. The save list uses the mod's handlers while the mod runs.

## The game's functions it touches (build e0f3ccfa)

The mod declares these sites in [`sites.toml`](sites.toml).

| Site | The game's function | Form | What the mod does there | Why |
|---|---|---|---|---|
| `save.captionMgrSize` | `f_80ee9370`, the caption manager's create | replace `mov w0, #0xb8` (engine) | asks for 16 bytes more a slot | the manager holds two arrays of 6 record pointers inside it |
| `save.captionMgrMade` | the same, after its constructor `f_80ee8d00` | replace `mov x0, x20` (engine) | points both arrays (normal, Master Quest) at N places in the tail | the game makes one record a place, and lists as many as the array's max |
| `save.captionHeap` | `f_80bd1590`, a record's create, the `bl` that makes its "CaptionData" | replace (engine) | the game's create first; when GameUI has no room, the heap made in its parent (ModuleSystem) while it keeps the reserve | GameUI's heap is sized for 12 records: with 50 a quest the 14th and up had none (#3509) |
| `save.captionHeapLoad` | `f_80bce850`, the picture step at a record's load | entry, can return (engine) | a record that holds a save but has no heap gets one before the step reads it | Master Quest's saved records (and any the reserve stopped) would have their "loadable" bit cleared otherwise |
| `save.chooseAuto` | `f_830506a0`, Save_ChooseSlot | entry, can return (engine) | chooses the autosave's slot over N ([`choose_auto`](src/choose.rs)) and writes it as the game does | the game's walk is over 6 slots, unrolled |
| `save.chooseManual` | `f_83310630`, SeqQueryGameDataGetManualSaveIndex's evaluate | entry, can return (engine) | the player's pick, else the game's rule over N; the game's notice of a changed output | the same, for the manual save |
| `save.captionRefresh` | `f_80bce300`, a saved slot's caption refreshed | entry, can return (engine) | finds the slot's record over N, refreshes it, sets the latest, sorts | the game looks among the first 6 places only: past 6 it refreshed a null record |
| `save.cardFill` | `f_833ec800`, SaveCard_Fill | entry (handler) | re-arms the card's captures (`saves.rearmCaptures`) | 6 cards are reused for N saves; a card's picture is a capture taken once |
| `save.overlayGuides` | `f_834248e0`, the app menu overlay's guides for its kind | entry (handler) | keeps the Save's overlay (kind 12) | its prompts become A Select, B Back, X Save as New |
| `save.listBegin` | `f_83305780`, SeqOneShotSetMapDataForCaption's calc (Save.module's [22]) | entry (handler) | makes the list's entries; the prompts | a Save begins |
| `save.listLoad` | `f_809e15c0`, SeqOneShotLoadScreen's calc | before, after the name's hash (handler) | the list's hash for the confirm's, for a node of Save.module | the Save loads the list in the confirm's place |
| `save.listOpen` | `f_832e2810`, SeqExecuteOpenScreen's enter | before, after the hash (handler) | the same | and opens it |
| `save.listCount` | `f_83420810`, the list's OnOpen | after its length's load (handler) | a Save's: the entries' count; Continue's and Load's: the saves held, at least 6 | the list's own length is every slot, empty ones included |
| `save.listRecord` | `f_833cd490`, the caption lookup | entry, can return (engine) | entry i is the entry's record | each card is filled from it |
| `save.listWaitOpen` | `f_832e8d70`, SeqExecuteWaitScreenButtonInputIgnoreDecideAnim's enter | before the lookup, the hash copied into w1 (handler) | the list's hash | the Save waits on the list's buttons; hooked past the copy, which an ExeFS mod may make a call to its own code |
| `save.listBack` | `f_83399160`, the button wait request's process | entry, can return (engine) | B answers Cancel; X (with room) answers Save, the new save's slot picked, and the confirm asked for in the list's place | the list has no Yes and No of its own |
| `save.listName` | the same, after the decided part's name | before (handler) | a card answers Save, its slot picked, and the confirm asked for in the list's place | the save is the confirm's: its card, its caption, its animations |
| `save.listDecideAnim` | `f_832e7710`, SeqExecuteWaitInputButtonDecideAnim's update | after its hash's load (handler) | the list's hash, kept in the node | the decide animation is the list's |
| `save.listAnimSkip` | `f_832e88f0`, SeqExecuteWaitScreenAnimEnd's update | entry, can return (engine) | a wait for the confirm's animations ends while the list is open | the list plays none of them |
| `save.listWaitUpdate` | `f_832e8e10`, SeqExecuteWaitScreenButtonInputIgnoreDecideAnim's update | entry, can return (engine) | held while the list and the confirm change places in the one Save, then the wait entered again on the new screen (`src/switch.rs`); the confirm's Back starts the change back | Save.module waits on one screen and has no way back from its confirm |
| `save.listClose` | `f_832dc130`, SeqExecuteCloseAndUnloadScreen's update | after its hash's load (handler) | the list's hash; the Save is over, the prompts with it; the confirm the list handed over to, closing after its save, ends it the same way | |
| `save.fileSlot` | `f_811f4910` | replace the slot store | Store the mapped folder number. | The writer needs a folder number. |
| `save.fileSlotOther` and `save.fileSlotThird` | `f_80cdc350` and `f_832e1db0` | replace the slot store | Store the mapped folder number and clear the quest flag used by the next store. | The mapped number already includes the quest offset. |

The core's sites it handles too (for the list's background and Save as New):

| Site | The game's function | What the mod does there | Why |
|---|---|---|---|
| `menu.update` | `f_802f1380`, every menu screen's update | on a list screen first seen, finds its panel `P_ListBg_00` by name and keeps its own y at rest | the layout moves the panel with the scroll (its own y 1320 plus ~436 an entry): no code of the list's names it |
| `menu.update` (the pause menu) | `f_802f1380` | Check the game’s save restriction and event state before showing the X prompt and again on activation. Focus Save and route the held X press to Select. | A queued press could reach a different screen or redirect a later ordinary Save. |
| `menu.focus` | `f_802ed660`, the pause menu's handler of a button getting the focus | the System page's Save button kept (`Pa_Button_00`, found from any `Pa_Button_NN`, 0x2c8 bytes apart) | its buttons are not in the pause menu's list of entries |
| `ui.paneDirty` | `f_8154caa0`, a pane's transform about to be remade (the core's since the save slots mod uses it beside the Widescreen mod, whose handler runs first) | that panel's own y put back to rest, its layout's and its own name checked first | the panel is made for the game's few saves: past them the list scrolled beyond its bottom edge |

The game's functions and data it calls or reads, the core's named locations (`saves.*` in
[`game/sites/sites.toml`](../../sites/sites.toml)):

| Location | What | Used by |
|---|---|---|
| `saves.manager` | the save manager's slot | the autosave's chooser (its ready test) |
| `saves.captionRef` | the slot holding the caption manager's holder | the manual save's chooser, the refresh, the list |
| `saves.noticeOwner` | the owner of the TLS slot the query notes a changed output in (the slot itself read and set on the game's thread, as nn::os's GetTlsValue and SetTlsValue do: `host_sys::thread`) | the manual save's chooser: the game's notice of a changed output |
| `saves.placeNow`, `saves.clockNow`, `saves.calendar`, `saves.dateLater` | the current place, the clock, its calendar, a record later than now | the choosers' place and same-hour rules |
| `saves.recordRefresh`, `saves.setLatest`, `saves.sortCaptions` | a record re-read, the latest slot, the arrays sorted | the refresh after a save |
| `saves.rearmCaptures` | a layout's captures taken again | the cards |
| `saves.listScreenVtable`, `saves.waitNodeVtable` | the list screen's and its button wait's vtables | the list: a request is the Save's |
| `saves.overlayVtable`, `saves.overlayGuides`, `saves.overlayShow`, `saves.overlayGuide`, `saves.layoutSetText` | the app menu overlay and its guides, a text pane's string | the prompts |
| `saves.screenMgrRef`, `saves.uiModuleRef`, `saves.screenLoad`, `saves.screenUnloader`, `saves.screenUnload`, `saves.screenClosed`, `saves.screenOpened`, `saves.confirmSetup`, `saves.waitEnter`, `saves.overlayTitle` | the UI's screens by their names' hashes, loaded, opened, closed and unloaded as the Sequence's screen nodes do; the confirm set up for a save; a button wait entered; the overlay's own title | the list and the confirm changing places in the one Save |
| `saves.pauseOverlayVtable`, `saves.pauseMenuVtable`, `saves.pauseGuides`, `saves.pauseGuide` | the pause menu's overlay and the pause menu; the overlay's "show n guides" (`f_80a88f60`) and "fill guide i" (`f_80a8acb0`) | Save as New's prompt |

## Not yet

- **Master Quest** is kept apart by the folders, but not yet played through with the mod.
- **The list's third prompt slot is the layout's, not yet the overlay's.** The system overlay's layout has two guide
  slots; the mod asks the core for a third (`game_core::layouts`, a copy of `Pa_Guide_01` as `Pa_Guide_02`, made as
  the game builds the layout: site `layout.build`). The layout gets it and lays out three, but the overlay finds its
  slots through its own UI's list of named panes, which resolves `Pa_Guide_02` to another pane: what shows in the third
  place is the pause menu's own "X Save as New" under it, and its X is the list's. Making the
  overlay drive the slot is #2642's.
- **Clicking the prompts** (Save as New, Select) is the core's, not this mod's (`game_core::menus`, #2642).
- "Save as New" is English; "Select" is the game's own (the pause overlay's message, the player's language).

## Tests

`cargo test -p sysmod-save-slots`: the choosers against the model, the entries, the counts, the manifest's sites and
rows. In the game (headless through the control bridge, which needs `HOS_SANDBOX=0` on Windows: the sandboxed game cannot
make the bridge's pipe): Pause > Save with manual saves (the list, X Save as New, an overwrite, Back), with autosaves only
(the confirm), one manual save (the game's own Save), the Load list past 6 (the folders `slot_12` up, the pictures,
the background), and Save as New (the prompt, X, the confirm into `slot_18`, the list after).
