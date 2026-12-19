//! The named locations: a function or a datum of the game's by its name, its guest address in this build.
//!
//! The core's `game/sites/sites.toml` (its `[[location]]` tables beside its sites, each with an entry a supported game
//! build) gives the address of each name below; the lift checks every one a build names (a function the lift found, a datum
//! in main's data, a name of this list: builder/crates/sites, `named`) and writes them into `gen/locations.c`, the
//! host's `hos_locations_resolved`. A build that does not name one has 0 for it, and what needs it is off there:
//! [`Location::func`] is `None`, and a datum's reads are refused (nothing below the guest's first megabyte is read). No
//! address of the game's is written in the game side's code for these. (This is the C's `host/game/locations.c` and
//! `locations.def`; docs/dev/reference/hooks.md#named-locations.)
//!
//! The builder reads the list below by its lines (`<ident> = "<name>",`, the ident the name with each dot an
//! underscore): keep one a line.
//!
//! The table is read once, at the first ask; after that each ask is a load.

use guest::GameFn;

macro_rules! locations {
    ($( $(#[$m:meta])* $id:ident = $name:literal, )*) => {
        /// A named location of the game's (host/game/locations.def's lines, in their order).
        #[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
        #[allow(non_camel_case_types)]
        pub enum Location {
            $( $(#[$m])* $id, )*
        }

        impl Location {
            /// Every location, in `locations.def`'s order.
            pub const ALL: &'static [Location] = &[$(Location::$id),*];

            /// Its name as `game/sites/sites.toml`'s `[[location]]` tables write it (`"items.pouchAdd"`).
            #[must_use]
            pub const fn name(self) -> &'static str {
                match self {
                    $(Location::$id => $name,)*
                }
            }
        }
    };
}

locations! {
    // ---- the items (crate::items) ----
    /// The pouch's add (`PouchContent::add`), at whose entry the pouch watch records what is added.
    items_pouchAdd = "items.pouchAdd",
    /// The event function that adds or removes an item (what the Debug tab's give called).
    items_addOrRemove = "items.addOrRemove",
    /// The pouch's count of an item (the manager, a frame, 0, 0).
    items_pouchCount = "items.pouchCount",
    /// The most of an item Link can hold now, which the pouch's add cuts its count to (the manager, a frame, 0, 0, as
    /// the count's): his largest bag's for ammunition, 0 with none.
    items_pouchMax = "items.pouchMax",
    /// The pouch itself.
    items_pouch = "items.pouch",
    /// The pouch's state.
    items_pouchState = "items.pouchState",
    /// The actor database (item names to actors).
    items_actorDb = "items.actorDb",
    /// An actor's info in the database.
    items_actorInfo = "items.actorInfo",
    /// The pouch's manager.
    items_pouchManager = "items.pouchManager",
    /// The script that names why an item was given.
    items_reasonScript = "items.reasonScript",
    /// The event function that asks the pickup window to show an item (the window the game shows over Link when he
    /// picks one up: the item's picture and how many he has).
    items_pickUpWindow = "items.pickUpWindow",
    /// The manager's look-up of one of its screens by its key (the manager, the key).
    items_uiScreen = "items.uiScreen",
    /// Screen manager lookup by the screen name hash.
    minimap_find = "minimap.find",
    /// The map screen vtable shared by the minimap and the pause map.
    minimap_class = "minimap.class",
    /// Gets the native array of usable-item or equipment candidate groups.
    items_shortcutGroups = "items.shortcutGroups",
    /// Resolves a candidate group in the native list for the current player.
    items_shortcutEntry = "items.shortcutEntry",
    /// Gets a candidate's resolved actor name.
    items_shortcutName = "items.shortcutName",
    /// The game's list predicate on a resolved candidate.
    items_shortcutAllowed = "items.shortcutAllowed",
    /// Resolves an actor name to a native usable-item ID.
    items_shortcutId = "items.shortcutId",
    /// Reads the current native item selection.
    items_shortcutCurrent = "items.shortcutCurrent",
    /// The native usable-item assignment routine.
    items_shortcutSelect = "items.shortcutSelect",
    /// The wheel's caller of the shared list builder.
    items_shortcutWheelQuery = "items.shortcutWheelQuery",
    /// The HUD's initial Quick Select rebuild.
    items_shortcutWheelOpen = "items.shortcutWheelOpen",
    /// Quick Select's rebuild when its active screen updates.
    items_shortcutWheelRefresh = "items.shortcutWheelRefresh",
    /// The Quick Select sort toggle rebuilds the list in the new order.
    items_shortcutWheelSort = "items.shortcutWheelSort",
    /// Reads the authoritative equipment name in the pouch's player context.
    items_readEquipment = "items.readEquipment",
    /// Reads the live wear state of an assigned accessory.
    items_accessoryWorn = "items.accessoryWorn",
    /// Assigns an equipment actor by name.
    items_equipByName = "items.equipByName",
    /// Clears the slot of the named equipped actor.
    items_clearEquipment = "items.clearEquipment",
    /// Detaches the live actor in a player equipment slot.
    items_clearLiveEquipment = "items.clearLiveEquipment",
    /// Notifies listeners of a native equipment change.
    items_equipmentChanged = "items.equipmentChanged",
    /// Sets whether Link wears the assigned accessory, without clearing the slot.
    items_setAccessoryWorn = "items.setAccessoryWorn",
    /// Reads a magic value in the pouch's player context.
    magic_readValue = "magic.readValue",
    /// Writes a magic value in the pouch's player context.
    magic_writeValue = "magic.writeValue",
    /// Gets the live magic component from Link's actor.
    magic_component = "magic.component",
    /// The component's native type identifier.
    magic_componentVtable = "magic.componentVtable",
    /// Begins the native meter refill animation.
    magic_refill = "magic.refill",

    // ---- the actors (crate::actors) and Link (crate::player) ----
    /// The GameActor method the game calls once per actor each frame (the actors.update site's function).
    actors_update = "actors.update",
    /// The request that plays an animation state on an actor (a record: actor, name, slot, speed, cross-fade).
    anim_request = "anim.request",
    /// A slot's animation removed with a cross-fade.
    anim_remove = "anim.remove",
    /// An animation variable set by name: a whole number.
    anim_setInt = "anim.setInt",
    /// The same, a float.
    anim_setFloat = "anim.setFloat",
    /// The same, a boolean.
    anim_setBool = "anim.setBool",
    /// A simple state graph's class.
    anim_graph = "anim.graph",
    /// A composite state graph's class.
    anim_graphParts = "anim.graphParts",
    /// GameActor's vtable: an actor is a GameActor when its first word is this.
    actors_vtable = "actors.vtable",
    /// A model unit's material visibility setter (its virtual +0x1c8): the unit, the material's index, shown.
    actors_materialSetVisible = "actors.materialSetVisible",
    /// The character controller's position change.
    actors_cctChangePosition = "actors.cctChangePosition",
    /// The actor's own position set (SeqOneShotSetPlayerPos's), direct with flag 0.
    actors_setPositionDirect = "actors.setPositionDirect",
    /// An actor handle's slot released: (slot, 1), the slot cleared when the handle is freed; 1 when it was.
    actors_handleRelease = "actors.handleRelease",
    /// The owned horse manager's (OwnedHorseMgr's) vtable: owned.horseWait acts on that manager only.
    actors_ownedHorseVtable = "actors.ownedHorseVtable",
    /// The character controller's rotation change.
    actors_cctChangeRotation = "actors.cctChangeRotation",
    /// The character controller's velocity set.
    actors_cctSetVelocity = "actors.cctSetVelocity",
    /// Link's character controller's vtable (what his component chain ends at).
    actors_cctVtable = "actors.cctVtable",
    /// What the event's clean-up writes into an actor link before releasing it.
    travel_linkReleased = "travel.linkReleased",
    /// The event request's arg, made empty.
    travel_argMake = "travel.argMake",
    /// The event request itself.
    travel_eventRequest = "travel.eventRequest",
    /// An actor link set.
    travel_linkSet = "travel.linkSet",
    /// An actor link released.
    travel_linkRelease = "travel.linkRelease",
    /// The menus' focus setter.
    menu_focusSet = "menu.focusSet",
    /// The item database's list of one of its pages.
    menu_itemList = "menu.itemList",
    /// An item entry's key, step one.
    menu_itemKeyA = "menu.itemKeyA",
    /// An item entry's key, step two.
    menu_itemKeyB = "menu.itemKeyB",
    /// An item entry's key, step three.
    menu_itemKeyC = "menu.itemKeyC",
    /// An item entry's pane's name.
    menu_itemPaneName = "menu.itemPaneName",
    /// The pane of a name in a layout.
    menu_layoutPane = "menu.layoutPane",
    /// A pane's position.
    menu_panePos = "menu.panePos",
    /// Key Items' refresh from its key buffer.
    menu_itemRefresh = "menu.itemRefresh",
    /// The world clock set, in seconds since midnight.
    debug_setTime = "debug.setTime",
    /// The slot of the game data's blackboard (the title skip reads the caption manager from saves.manager).
    title_blackboardHolder = "title.blackboardHolder",
    /// One of the save list's records, read by index.
    title_captionRecord = "title.captionRecord",
    /// The blackboard's value found by its hash.
    title_blackboardFind = "title.blackboardFind",
    /// An integer written into the blackboard.
    title_blackboardSetInt = "title.blackboardSetInt",
    /// The music manager's class.
    sound_musicVtable = "sound.musicVtable",
    /// The song playbacks' note module's class.
    sound_songNoteVtable = "sound.songNoteVtable",
    /// The one-frame cues' module's class (the sound gate never holds this module).
    sound_eventCueVtable = "sound.eventCueVtable",
    /// The slot of the sound system's engine pointer.
    sound_engineSlot = "sound.engineSlot",
    /// A box light's class.
    light_boxVtable = "light.boxVtable",
    /// The map preload manager's class.
    map_bancMgrVtable = "map.bancMgrVtable",
    /// A layout's part by its name (page, name).
    menu_buttonPart = "menu.buttonPart",
    /// The game's allocation (size, heap, alignment).
    menu_buttonAlloc = "menu.buttonAlloc",
    /// A button object's constructor (button, part).
    menu_buttonNew = "menu.buttonNew",
    /// A button object's set-up (button, heap).
    menu_buttonInit = "menu.buttonInit",
    /// Starts a layout animation (animation, s0 the speed, w1 a flag the game gives 1 for the cursor loop and 0 for the others).
    menu_buttonAnimPlay = "menu.buttonAnimPlay",
    /// Stops a layout animation (animation).
    menu_buttonAnimStop = "menu.buttonAnimStop",
    /// A button object's Decide animation, the click (button object).
    menu_buttonDecide = "menu.buttonDecide",
    /// A button control's Select animation: the glow of a button the cursor is on (control).
    menu_buttonSelect = "menu.buttonSelect",
    /// A button control's UnSelect animation: the look of a button the cursor is not on (control).
    menu_buttonUnselect = "menu.buttonUnselect",
    /// The pause screen's UI sound, picked by the control's name and the suffix (owner, control, suffix).
    menu_buttonSound = "menu.buttonSound",
    /// A layout's pane by index (layout, index).
    menu_buttonPane = "menu.buttonPane",
    /// A text box given a message (pane, {text, length, -1}, 0).
    menu_buttonText = "menu.buttonText",
    /// A physics body's velocity set.
    actors_bodySetVelocity = "actors.bodySetVelocity",
    /// A physics body's transform set.
    actors_bodySetTransform = "actors.bodySetTransform",
    /// An actor's damage registration.
    actors_registerDamage = "actors.registerDamage",
    /// An actor's sound event played by its key (its sound object, a cell holding the key's text, the mode; x8 a 16-byte
    /// handle back): crate::sounds.
    actors_soundPlay = "actors.soundPlay",
    /// The shootable state.
    actors_shootableState = "actors.shootableState",
    /// The behaviour-tree node's verb name.
    actors_bsaVerbName = "actors.bsaVerbName",

    // ---- attaching (crate::attach) ----
    /// The model bind's vtable.
    attach_modelBindVtable = "attach.modelBindVtable",
    /// The model bind's set.
    attach_modelBindSet = "attach.modelBindSet",
    /// The model bind's clear.
    attach_modelBindClear = "attach.modelBindClear",
    /// The link's set.
    attach_linkSet = "attach.linkSet",
    /// The link's class.
    attach_linkClass = "attach.linkClass",

    // ---- the answered queries (crate::queries) ----
    /// The behaviour-tree query "is dead".
    queries_dead = "queries.dead",
    /// The behaviour-tree query "is thrown".
    queries_thrown = "queries.thrown",
    /// The behaviour-tree query "is put away".
    queries_put = "queries.put",

    // ---- pausing and the layers (crate::pause) ----
    /// The game's pause request.
    pause_request = "pause.request",
    /// The game's pause release.
    pause_release = "pause.release",
    /// The pause manager.
    pause_manager = "pause.manager",
    /// A UI layer's visibility set.
    pause_layerSetVisible = "pause.layerSetVisible",
    /// The UI layers' names.
    pause_layerNames = "pause.layerNames",
    /// The UI layers' list.
    pause_layerList = "pause.layerList",
    /// The conversation log's screen (its vtable, compared to a screen's first word).
    pause_messageLogVtable = "pause.messageLogVtable",

    // ---- the game's state (crate::state) and flags (crate::flags) ----
    /// The event manager.
    state_eventMgr = "state.eventMgr",
    /// The world.
    state_world = "state.world",
    /// The world clock's time.
    state_worldClockTime = "state.worldClockTime",
    /// GameDataMgr's holder, as ReserveBancChange's readers load it.
    flags_manager = "flags.manager",
    /// The game's own Bool setter (GameDataMgr, value, hash).
    flags_setBool = "flags.setBool",
    /// The game's own Enum setter (GameDataMgr, the hash of the value's name, hash): the Bool one's queue, in the Enum
    /// container.
    flags_setEnum = "flags.setEnum",
    /// The game's own Int adder (GameDataMgr, delta, hash): what the game calls with 1 for each bottle given.
    flags_addInt = "flags.addInt",

    // ---- the rewards and the rules (crate::rewards, crate::rules) ----
    /// Where a placement's drop is read.
    rewards_dropRead = "rewards.dropRead",
    /// An item-get message's builder (out, &name): its label made from the name and looked up.
    rewards_messageLabel = "rewards.messageLabel",
    /// An item-get caption's builder (out, &name, second): as the message's.
    rewards_captionLabel = "rewards.captionLabel",
    /// The life component's apply.
    rules_lifeApply = "rules.lifeApply",
    /// The life component's vtable.
    rules_lifeVtable = "rules.lifeVtable",
    /// The life component's init.
    rules_lifeInit = "rules.lifeInit",
    /// Adds or takes off a name in a life component's no-reaction invincibility list (crate::invincible).
    player_lifeInvincible = "player.lifeInvincible",
    /// The variable holding the attention system, whose link names what Link is locked on to (crate::player::target).
    player_attention = "player.attention",
    /// Empties an attention component's list of candidates under its mutex (crate::player::lock_on_link_update).
    player_attentionClear = "player.attentionClear",
    /// The attention component's vtable: tells Link's attention component (crate::player::lock_on_link_update).
    player_attentionClass = "player.attentionClass",
    /// The attention system's update, where the site player.lockOnPick is: tells a build that has it
    /// (crate::player::prefer_target).
    player_attentionUpdate = "player.attentionUpdate",
    /// The variable holding the object Navi is found from (crate::player::attention).
    player_naviOwner = "player.naviOwner",
    /// Slot 0 of Navi's part's vtable: tells her part (crate::player::attention).
    player_naviClass = "player.naviClass",
    /// Where a shop's price is read.
    rules_priceRead = "rules.priceRead",
    /// A heal pickup.
    rules_healPickup = "rules.healPickup",
    /// Fall damage.
    rules_fallDamage = "rules.fallDamage",
    /// OneShotPushToEmptyBottle.
    rules_bottlePush = "rules.bottlePush",
    /// A bottle's content.
    rules_bottleContent = "rules.bottleContent",

    // ---- spawning (crate::spawn) ----
    /// The actor manager.
    spawn_actorMgr = "spawn.actorMgr",
    /// The actor system.
    spawn_actorSys = "spawn.actorSys",
    /// The vtable a spawn matches its actor by.
    spawn_matchVtable = "spawn.matchVtable",
    /// An empty text.
    spawn_emptyText = "spawn.emptyText",
    /// The actor create.
    spawn_create = "spawn.create",
    /// A request taken.
    spawn_take = "spawn.take",
    /// A request dropped.
    spawn_drop = "spawn.drop",
    /// The queue's find.
    spawn_queueFind = "spawn.queueFind",
    /// A request freed.
    spawn_requestFree = "spawn.requestFree",
    /// A delete requested.
    spawn_requestDelete = "spawn.requestDelete",
    /// An actor deleted.
    spawn_actorDelete = "spawn.actorDelete",
    /// An actor's matrix set.
    spawn_setMatrix = "spawn.setMatrix",
    /// An actor faded out and deleted.
    spawn_fadeDelete = "spawn.fadeDelete",
    /// A placement's respawn flag set.
    spawn_respawnSet = "spawn.respawnSet",

    // ---- the mods' navmesh queries (crate::nav) ----
    /// The closest point on the navmesh to a position.
    nav_closest = "nav.closest",
    /// The variable holding the navmesh manager.
    nav_manager = "nav.manager",

    // ---- the mods' rays (crate::rays) ----
    /// The ray query's execute.
    rays_execute = "rays.execute",
    /// The ray query's filter init.
    rays_filterInit = "rays.filterInit",
    /// The ray query's vtable.
    rays_queryVtable = "rays.queryVtable",
    /// The ray filter's vtable slot.
    rays_filterVtableSlot = "rays.filterVtableSlot",
    /// The every-hit ray query's constructor.
    rays_allInit = "rays.allInit",
    /// A hit list's vtable.
    rays_hitsVtable = "rays.hitsVtable",
    /// A hit list's clear.
    rays_hitsClear = "rays.hitsClear",
    /// The shape query's constructor.
    shapes_queryInit = "shapes.queryInit",
    /// The shape query's run.
    shapes_execute = "shapes.execute",
    /// A sphere built in a shape query.
    shapes_sphereBuild = "shapes.sphereBuild",
    /// A capsule built in a shape query.
    shapes_capsuleBuild = "shapes.capsuleBuild",
    /// A box built in a shape query.
    shapes_boxBuild = "shapes.boxBuild",
    /// The sphere query class's slot.
    shapes_sphereClassSlot = "shapes.sphereClassSlot",
    /// The capsule query class's slot.
    shapes_capsuleClassSlot = "shapes.capsuleClassSlot",
    /// The box query class's slot.
    shapes_boxClassSlot = "shapes.boxClassSlot",
    /// The sphere query's destructor.
    shapes_sphereFree = "shapes.sphereFree",
    /// The capsule query's destructor.
    shapes_capsuleFree = "shapes.capsuleFree",
    /// The box query's destructor.
    shapes_boxFree = "shapes.boxFree",

    // ---- the player camera's mouse look (crate::camera::mouse) ----
    /// The guest word holding the object the player camera's inputs are in (what it eases to is made from): an input
    /// recording keeps them and a replay holds them to it.
    camera_viewInputs = "camera.viewInputs",
    /// The slot of CameraMgr's pointer (the gameplay camera's manager).
    camera_managerHolder = "camera.managerHolder",
    /// `sead::LookAtCamera`'s vtable: only such a view is a gameplay view.
    camera_lookAtVtable = "camera.lookAtVtable",
    /// ExecutePlayerCameraLockOn's node vtable.
    camera_lockOnVtable = "camera.lockOnVtable",
    /// ExecutePlayerCameraTarget's node vtable.
    camera_targetVtable = "camera.targetVtable",

    // ---- the game's thread wrapper and its core cache (host/hos_thread.c reads them, by their names) ----
    /// The entry of the game's thread wrapper: its argument's +0xb0 is the thread's core mask, +0xb8 the thread.
    thread_wrapperEntry = "thread.wrapperEntry",
    /// The TLS slot of the game's core cache, where the trampoline writes the core + 1.
    thread_coreTlsKey = "thread.coreTlsKey",
    /// The slot of the object whose +0x48 is the core cache's TLS slot.
    thread_coreTlsOwner = "thread.coreTlsOwner",

    // ---- the engine's sites' callbacks (crate::engine, and the widescreen mod's access) ----
    /// The time slot.
    time_slot = "time.slot",
    /// The cloth's clock.
    cloth_clock = "cloth.clock",
    /// Widescreen: the shortcut background kept.
    wide_keepShortcutBg = "wide.keepShortcutBg",
    /// Widescreen: the common layout kept.
    wide_keepCommon = "wide.keepCommon",
    /// Widescreen: the event fade kept.
    wide_keepEventFade = "wide.keepEventFade",
    /// Widescreen: the loading fade kept.
    wide_keepLoadingFade = "wide.keepLoadingFade",
    /// Widescreen: the system overlay kept.
    wide_keepSystemOverlay = "wide.keepSystemOverlay",
    /// Widescreen: a picture's record packed into a frame's constants, which it returns through x8.
    wide_recordPack = "wide.recordPack",
    /// Widescreen: a picture's drawer, drawn with the constants it keeps.
    wide_recordDraw = "wide.recordDraw",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the hearts, magic and item shortcuts.
    wide_hudPlayerStatus = "wide.hudPlayerStatus",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the dive gauge.
    wide_hudDiveGauge = "wide.hudDiveGauge",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the action prompts.
    wide_hudDoCommand = "wide.hudDoCommand",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the action guide.
    wide_hudActionGuide = "wide.hudActionGuide",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the control guide.
    wide_hudCtrlGuide = "wide.hudCtrlGuide",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the horse gauge.
    wide_hudHorseGauge = "wide.hudHorseGauge",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the text box.
    wide_hiddenDialog = "wide.hiddenDialog",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the speaker's name.
    wide_hiddenNickname = "wide.hiddenNickname",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the ocarina.
    wide_hiddenOcarina = "wide.hiddenOcarina",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a message, in play.
    wide_hiddenMessageInGame = "wide.hiddenMessageInGame",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a message, in a demo.
    wide_hiddenMessageDemo = "wide.hiddenMessageDemo",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a balloon message.
    wide_hiddenBalloonMessage = "wide.hiddenBalloonMessage",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a talk message.
    wide_hiddenTalk = "wide.hiddenTalk",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the lock-on cursor's screen.
    wide_hiddenAttentionLockOn = "wide.hiddenAttentionLockOn",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a number display.
    wide_chatHiddenNumDisplay = "wide.chatHiddenNumDisplay",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a mini-game's number display.
    wide_chatHiddenNumDisplayMiniGame = "wide.chatHiddenNumDisplayMiniGame",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a mini-game's hearts.
    wide_chatHiddenPlayerStatusMiniGame = "wide.chatHiddenPlayerStatusMiniGame",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a mini-game's timer.
    wide_chatHiddenTimer = "wide.chatHiddenTimer",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: a pick-up prompt.
    wide_chatHiddenPickUp = "wide.chatHiddenPickUp",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the action guide's tips.
    wide_chatHiddenActionGuideTips = "wide.chatHiddenActionGuideTips",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the action guide's tutorial.
    wide_chatHiddenActionGuideTutorial = "wide.chatHiddenActionGuideTutorial",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the skip-event prompt.
    wide_chatHiddenEventSkip = "wide.chatHiddenEventSkip",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: the pointer.
    wide_chatHiddenPointer = "wide.chatHiddenPointer",
    /// Widescreen: one of the 2D screens kept or hidden by the wide layout: an enemy's info.
    wide_chatHiddenEnemyInfo = "wide.chatHiddenEnemyInfo",

    // ---- the present and the output preview (host/nvn_native.c reads it, by its name) ----
    /// The slot of the game's framework object (its graphics at +0xd8), whose flag the preview's window swap sets.
    present_framework = "present.framework",

    // ---- the simulated turf (the grass system mod, game/mods/grass) ----
    /// The slot of the scene manager, whose native scene's turf holder has the area's turf resource.
    turf_sceneManager = "turf.sceneManager",
    /// The turf resource's class: a resource is the turf when its first word is this.
    turf_resourceVtable = "turf.resourceVtable",

    // ---- the fluid effects system mod (game/mods/fluid-effects) ----
    /// The slot of the root holding the game's effects.
    fluidEffects_root = "fluidEffects.root",
    /// The fluid manager's class, checked before changing its enabled flag.
    fluidEffects_managerVtable = "fluidEffects.managerVtable",

    // ---- the save slots mod's access (game/mods/save-slots: its README says what each is for) ----
    /// The save manager's slot (as Save_ChooseSlot reads it).
    saves_manager = "saves.manager",
    /// The slot holding the caption manager's holder.
    saves_captionRef = "saves.captionRef",
    /// The owner of the TLS slot the manual save's query notes a changed output in.
    saves_noticeOwner = "saves.noticeOwner",
    /// The save and load list screen's vtable.
    saves_listScreenVtable = "saves.listScreenVtable",
    /// The title's button wait node's vtable.
    title_waitNodeVtable = "title.waitNodeVtable",
    /// The list's button wait node's vtable.
    saves_waitNodeVtable = "saves.waitNodeVtable",
    /// The app menu overlay's vtable.
    saves_overlayVtable = "saves.overlayVtable",
    /// The current place's string.
    saves_placeNow = "saves.placeNow",
    /// The clock's seconds.
    saves_clockNow = "saves.clockNow",
    /// Seconds into calendar fields.
    saves_calendar = "saves.calendar",
    /// A caption record's date later than the clock's.
    saves_dateLater = "saves.dateLater",
    /// A caption record read again from its slot.
    saves_recordRefresh = "saves.recordRefresh",
    /// The caption manager's latest slot.
    saves_setLatest = "saves.setLatest",
    /// The caption manager's arrays sorted.
    saves_sortCaptions = "saves.sortCaptions",
    /// A layout's captures taken again.
    saves_rearmCaptures = "saves.rearmCaptures",
    /// The overlay's guides for its kind.
    saves_overlayGuides = "saves.overlayGuides",
    /// The overlay's first n guides shown.
    saves_overlayShow = "saves.overlayShow",
    /// One overlay guide's key and label.
    saves_overlayGuide = "saves.overlayGuide",
    /// A text pane's string set.
    saves_layoutSetText = "saves.layoutSetText",
    /// A layout message's text, by its file and key.
    saves_layoutMessage = "saves.layoutMessage",
    /// The pause overlay's message file.
    saves_pauseMessages = "saves.pauseMessages",
    /// The slot holding the UI's screen manager.
    saves_screenMgrRef = "saves.screenMgrRef",
    /// The slot holding the UI module.
    saves_uiModuleRef = "saves.uiModuleRef",
    /// A screen loaded by its name's hash.
    saves_screenLoad = "saves.screenLoad",
    /// The slot holding what unloads screens.
    saves_screenUnloader = "saves.screenUnloader",
    /// A screen unloaded by its name's hash.
    saves_screenUnload = "saves.screenUnload",
    /// Whether a screen is closed.
    saves_screenClosed = "saves.screenClosed",
    /// Whether a screen is open.
    saves_screenOpened = "saves.screenOpened",
    /// The save confirm set up.
    saves_confirmSetup = "saves.confirmSetup",
    /// A screen button wait entered.
    saves_waitEnter = "saves.waitEnter",
    /// The app menu overlay's title from its kind.
    saves_overlayTitle = "saves.overlayTitle",
    /// The pause menu's overlay's vtable.
    saves_pauseOverlayVtable = "saves.pauseOverlayVtable",
    /// The pause menu's vtable.
    saves_pauseMenuVtable = "saves.pauseMenuVtable",
    /// The pause overlay's first n guides shown.
    saves_pauseGuides = "saves.pauseGuides",
    /// One pause overlay guide's key and label.
    saves_pauseGuide = "saves.pauseGuide",
    /// The pointer to what holds the save manager.
    saves_managerHolder = "saves.managerHolder",
    /// The save manager.
    saves_managerOf = "saves.managerOf",
    /// An autosave asked of the save manager.
    saves_request = "saves.request",
    /// Where the queueing call into the save manager returns to: the save trace's first check.
    saves_queueCaller = "saves.queueCaller",
    /// A Transition autosave asked from the routine just before the queueing one (its reason is 6).
    saves_transitionSiteReason6 = "saves.transitionSiteReason6",
    /// A Transition autosave asked from the routine just after it (its reason is 2).
    saves_transitionSiteReason2 = "saves.transitionSiteReason2",
    /// A Transition autosave asked from the scene sequence (its reason is 1).
    saves_transitionSiteReason1 = "saves.transitionSiteReason1",
    // ---- the menus' screens (crate::menus, and the widescreen mod's) ----
    /// Key Items' page screen (its vtable, compared to a screen's first word).
    menu_keyItemsVtable = "menu.keyItemsVtable",
    /// Threads of Time's page screen.
    menu_threadsVtable = "menu.threadsVtable",
    /// The R button's item choice carousel.
    menu_itemChoiceVtable = "menu.itemChoiceVtable",
    /// The title and file select screen.
    menu_titleScreenVtable = "menu.titleScreenVtable",

    // ---- the map screens (crate::map) ----
    /// Plays one of Navi's voice lines (her voice object, a cell holding the line's name, the mode; x8 a 16-byte
    /// handle back).
    navi_voicePlay = "navi.voicePlay",
    /// A layout part's root pane (the map markers' pictures).
    map_paneRoot = "map.paneRoot",
    /// A pane under a pane, by name.
    map_paneFind = "map.paneFind",
    /// A picture pane's textures' holder.
    map_paneTextures = "map.paneTextures",
    /// A texture bound to a picture pane's textures.
    map_paneBind = "map.paneBind",
    /// A pane's scale set.
    map_paneScale = "map.paneScale",
    /// A pane shown or hidden.
    map_paneVisible = "map.paneVisible",
    /// The pause map's floor change asked (the floor's picture loaded, then the icons, the tabs and the picture moved).
    map_floorRequest = "map.floorRequest",
    /// A floor tab of the pause map shown chosen or not.
    map_floorTab = "map.floorTab",
    // ---- the HUD's heart gauge (crate::heart_gauge) ----
    /// The directory's lookup.
    hud_find = "hud.find",
    /// The heart gauge's sync with Link's life and heart containers.
    hud_heartGaugeSync = "hud.heartGaugeSync",
    /// The enter's second call.
    hud_heartGaugeShow = "hud.heartGaugeShow",

    // ---- the out-of-memory retry (crate::fixes::heap_retry) ----
    // (each is the instruction after its hook site above: the site's function, at the site's offset plus one
    // instruction; the retry matches the live link register against these, and a checker keeps the pairing)
    /// Where the first model buffer's tryAlloc returns to (`heap.cpuAlloc`, one instruction on).
    heap_cpuAllocReturn = "heap.cpuAllocReturn",
    /// ... the second model buffer's (`heap.cpuAllocOther`).
    heap_cpuAllocOtherReturn = "heap.cpuAllocOtherReturn",
    /// The model object's tryAlloc call itself, the place the fill knob names when a crash report names none
    /// (`heap.objectAlloc`).
    heap_objectAllocCall = "heap.objectAllocCall",
    /// Where that tryAlloc returns to (`heap.objectAlloc`, one instruction on).
    heap_objectAllocReturn = "heap.objectAllocReturn",
    /// ... the first object buffer's (`heap.objectBuffer`).
    heap_objectBufferReturn = "heap.objectBufferReturn",
    /// ... the second object buffer's (`heap.objectBufferOther`).
    heap_objectBufferOtherReturn = "heap.objectBufferOtherReturn",
    /// ... the model block's buffer (`heap.blockBuffer`).
    heap_blockBufferReturn = "heap.blockBufferReturn",
    /// ... the model block's object (`heap.blockObject`).
    heap_blockObjectReturn = "heap.blockObjectReturn",
}

/// How many named locations there are.
pub const COUNT: usize = Location::ALL.len();

impl Location {
    /// Its guest address in this build, 0 when this build names none.
    #[must_use]
    pub fn addr(self) -> u64 {
        #[cfg(any(test, feature = "fake"))]
        {
            fake::get(self)
        }
        #[cfg(not(any(test, feature = "fake")))]
        {
            resolved()[self as usize]
        }
    }

    /// The location as a function of the game's: `None` when this build names none, or has no function there.
    #[must_use]
    pub fn func(self) -> Option<GameFn> {
        let a = self.addr();
        let f = GameFn(a);
        (a != 0 && f.exists()).then_some(f)
    }

    /// The location by its name, `None` for a name `locations.def` has not.
    #[must_use]
    pub fn by_name(name: &str) -> Option<Self> {
        Self::ALL.iter().copied().find(|l| l.name() == name)
    }
}

/// The host's table, read once: one address each, by [`Location`]'s order.
#[cfg(not(any(test, feature = "fake")))]
fn resolved() -> &'static [u64; COUNT] {
    static TABLE: std::sync::OnceLock<[u64; COUNT]> = std::sync::OnceLock::new();
    TABLE.get_or_init(|| {
        let mut out = [0u64; COUNT];
        // (the host's pairs of name and address, as the lift wrote them; a name not ours is another build's)
        for (name, addr) in host_sys::locations::resolved() {
            if let Some(l) = Location::by_name(&name) {
                out[l as usize] = addr;
            }
        }
        out
    })
}

/// Named locations a test sets: each test thread has its own, empty (every location 0) until set.
#[cfg(any(test, feature = "fake"))]
pub mod fake {
    use std::cell::RefCell;

    use super::{COUNT, Location};

    thread_local! {
        static TABLE: RefCell<[u64; COUNT]> = const { RefCell::new([0; COUNT]) };
    }

    pub(super) fn get(at: Location) -> u64 {
        TABLE.with(|t| t.borrow()[at as usize])
    }

    /// Sets a location's address for this test thread.
    pub fn set(at: Location, addr: u64) {
        TABLE.with(|t| t.borrow_mut()[at as usize] = addr);
    }

    /// Every location back to 0 for this test thread.
    pub fn reset() {
        TABLE.with(|t| *t.borrow_mut() = [0; COUNT]);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_the_defs_and_unique() {
        assert_eq!(Location::flags_manager.name(), "flags.manager");
        assert_eq!(Location::by_name("spawn.respawnSet"), Some(Location::spawn_respawnSet));
        let mut names: Vec<_> = Location::ALL.iter().map(|l| l.name()).collect();
        names.sort_unstable();
        names.dedup();
        assert_eq!(names.len(), COUNT);
        // (the builder checks a build's names against this list by the ident: the name with each dot an underscore)
        for l in Location::ALL {
            assert_eq!(format!("{l:?}"), l.name().replace('.', "_"));
        }
    }

    #[test]
    fn an_unnamed_location_is_zero_and_no_function() {
        fake::reset();
        host_sys::fake::reset();
        assert_eq!(Location::pause_request.addr(), 0);
        assert_eq!(Location::pause_request.func(), None);
        fake::set(Location::pause_request, 0x8100_0000);
        assert_eq!(Location::pause_request.addr(), 0x8100_0000);
        assert_eq!(Location::pause_request.func(), None, "named, but the build has no function there");
        host_sys::fake::add_function(0x8100_0000, |_| host_sys::call::CallResult::default());
        assert_eq!(Location::pause_request.func(), Some(GameFn(0x8100_0000)));
    }
}
