//! The groups: the story's parts and the side quests, and the words that tell their flags. This table is the only part
//! written by hand (the story's order and the words: names only, no data of the game's): which flags there are, their
//! names, the chests and every text are read from the player's own files.
//!
//! A flag is a group's when its name begins with one of its areas (then `_` or `.`), or `DungeonInfo.<area>.`, or one
//! of its name's parts begins with one of its words (a boss's); else the last group of a chapter its name names
//! (`SageOfWater_EscapeFromWaterTemple` is the Water Temple's; a side quest's drops `SubEvent_`). Collectibles,
//! positional and fight words and talks are no group's ([`collectible`], [`transient`]).

/// A chapter a group moves, and the step it ends at.
#[derive(Debug, Clone, Copy)]
pub struct StepDef {
    /// The chapter's Enum (`Step_<chapter>`).
    pub chapter: &'static str,
    /// The step the group ends at (`None`: the last, `Complete`); an earlier group of the same chapter ends before it.
    pub to: Option<&'static str>,
}

/// A group of the table.
#[derive(Debug, Clone, Copy)]
pub struct GroupDef {
    /// Its key.
    pub key: &'static str,
    /// Its label in English.
    pub label: &'static str,
    /// A side quest.
    pub side: bool,
    /// The chapters it moves.
    pub steps: &'static [StepDef],
    /// Its maps' folders in `Banc/`, also its flags' first word (`ForestTemple_...`, `DungeonInfo.ForestTemple.`).
    pub areas: &'static [&'static str],
    /// Other first words of a name's parts that are its (a boss's).
    pub words: &'static [&'static str],
    /// What Link has after it that no chest of its gives (the Inventory editor's names).
    pub rewards: &'static [&'static str],
    /// First words of names shown with it but never set by its switch (a boss rush's records).
    pub shown: &'static [&'static str],
}

const fn step(chapter: &'static str) -> StepDef {
    StepDef { chapter, to: None }
}

const fn step_to(chapter: &'static str, to: &'static str) -> StepDef {
    StepDef { chapter, to: Some(to) }
}

const fn story(
    key: &'static str,
    label: &'static str,
    steps: &'static [StepDef],
    areas: &'static [&'static str],
    words: &'static [&'static str],
    rewards: &'static [&'static str],
) -> GroupDef {
    GroupDef { key, label, side: false, steps, areas, words, rewards, shown: &[] }
}

const fn side(
    key: &'static str,
    label: &'static str,
    steps: &'static [StepDef],
    areas: &'static [&'static str],
    rewards: &'static [&'static str],
) -> GroupDef {
    GroupDef { key, label, side: true, steps, areas, words: &[], rewards, shown: &[] }
}

/// The groups whose first area is another thing than they are, so its name is not theirs: the child's half of the Spirit
/// Temple is in the Desert Colossus's maps, and Epona is won at the ranch.
pub const NOT_ITS_AREA: &[&str] = &["spirit_temple_child", "epona"];

/// The groups, the story's in its order, then the side quests (their own chapters, never moved by the story's groups).
///
/// The split chapters' steps are read from where the game uses them: the Door of Time's Step05 is the Song of Time
/// learnt with the door still shut (the altar's event opens it, Step06, and the Master Sword ends it); `SageOfWater` to
/// Step05 is the Ice Cavern (Iron Boots, Serenade), `SageOfShadow` to `GetGlassTruth` the Bottom of the Well,
/// `SageOfSpirit` to Step03 Gerudo Fortress (the card) and to Step07_00 the child's Spirit Temple. A part's rewards are
/// what Link has by the step it ends at: the Nocturne is learnt on the way to `GoToDungeon`, before the Well.
pub const GROUPS: &[GroupDef] = &[
    story(
        "deku_tree",
        "Deku Tree",
        &[step("Step_Meet_DekuTree"), step("Step_Get_StoneOfForest")],
        &["InsideTheDekuTree"],
        &["Gohma"],
        &["Weapon_Sword_Kokiri", "Weapon_Shield_Deku", "Item_Ocarina_Fairy", "Item_Stone_Forest"],
    ),
    story(
        "hyrule_castle",
        "Hyrule Castle",
        &[step("Step_Goto_HyruleCastle"), step_to("Step_DoorOfTime", "Step02")],
        &["HyruleCastle"],
        &[],
        &["Item_ZeldaLetter", "Item_Melody_ZeldaLullaby"],
    ),
    story(
        "dodongos_cavern",
        "Dodongo's Cavern",
        &[step("Step_Get_StoneOfFire")],
        &["DodongoCavern"],
        &["KingDodongo"],
        &["Item_Melody_SariaSong", "Item_Gauntlet_Goron", "Item_Stone_Fire"],
    ),
    GroupDef {
        key: "jabu_jabu",
        label: "Jabu-Jabu's Belly",
        side: false,
        steps: &[step("Step_Get_StoneOfWater")],
        areas: &["InsideJabuJabuBelly", "Insidejabujabu"],
        words: &["Barinade"],
        rewards: &["Item_Stone_Water"],
        // (the game's own spelling, for its lift's switches)
        shown: &["InsidejaubjabuBelly"],
    },
    story(
        "ocarina_of_time",
        "The Ocarina",
        &[step_to("Step_DoorOfTime", "Step05")],
        &[],
        &[],
        &["Item_Ocarina_Time", "Item_Melody_TimeSong"],
    ),
    story(
        "door_of_time",
        "Door of Time",
        &[step("Step_DoorOfTime")],
        &["DoorOfTime", "TimeTemple"],
        &["TimeTempleDoor", "TimeTemple_DeleteLightShaft"],
        &["Weapon_Sword_Master"],
    ),
    story(
        "forest_temple",
        "Forest Temple",
        &[step("Step_SageOfForest")],
        &["ForestTemple"],
        &["PhantomGanon"],
        &["Item_Hookshot", "Item_Melody_ForestMinuet", "Item_Medal_Forest", "Item_Melody_LightPrelude"],
    ),
    story(
        "fire_temple",
        "Fire Temple",
        &[step("Step_SageOfFire")],
        &["FireTemple"],
        &["Volvagia"],
        &["Armor_Adult_Goron", "Item_Melody_FireBolero", "Item_Medal_Fire"],
    ),
    story(
        "ice_cavern",
        "Ice Cavern",
        &[step_to("Step_SageOfWater", "Step05")],
        &["IceCavern"],
        &[],
        &["Armor_Adult_HeavyBoot", "Armor_Adult_Zora", "Item_Melody_WaterSerenade"],
    ),
    story(
        "water_temple",
        "Water Temple",
        &[step("Step_SageOfWater")],
        &["WaterTemple"],
        &["Morpha"],
        &["Item_Medal_Water"],
    ),
    story(
        "bottom_of_the_well",
        "Bottom of the Well",
        &[step_to("Step_SageOfShadow", "GetGlassTruth")],
        &["BottomOfTheWell"],
        &[],
        &["Item_Melody_ShadowNocturne", "Item_GlassTruth"],
    ),
    story(
        "shadow_temple",
        "Shadow Temple",
        &[step("Step_SageOfShadow")],
        &["ShadowTemple"],
        &["BongoBongo"],
        &["Item_Medal_Shadow"],
    ),
    story(
        "gerudo_fortress",
        "Gerudo Fortress",
        &[step_to("Step_SageOfSpirit", "Step03")],
        &["GerudoFortress", "GerudoValley"],
        &[],
        &["Item_Token_Gerudo"],
    ),
    story(
        "spirit_temple_child",
        "Spirit Temple (child)",
        &[step_to("Step_SageOfSpirit", "Step07_00")],
        &["DesertColossus"],
        &[],
        &["Item_Melody_SpiritRequiem", "Armor_Adult_Gauntlet_Silver"],
    ),
    story(
        "spirit_temple_adult",
        "Spirit Temple (adult)",
        &[step("Step_SageOfSpirit")],
        &["SpiritTemple"],
        &["Twinrova", "KotakeKoume"],
        &["Weapon_Shield_Mirror", "Item_Medal_Spirit"],
    ),
    story(
        "ganons_castle",
        "Ganon's Castle",
        &[step("Step_AllSage")],
        &["InsideGanonCastle", "GanonCastle"],
        &[],
        &["Item_Medal_Light", "Item_Arrow_Light"],
    ),
    story(
        "ganon",
        "Ganon",
        &[step("Step_Defeat_Ganon"), step("Step_EscapeFromCrumblingGanonCastle")],
        &["FinalBattleField", "EscapeFromCrumblingGanonCastle"],
        &["DungeonBossGanon", "DungeonBossGanondorf", "FinalBattle"],
        &[],
    ),
    side("epona", "Epona", &[step("Step_Get_Epona")], &["LonLonRanch"], &["Item_Melody_EponaSong"]),
    side(
        "biggorons_sword",
        "Biggoron's Sword",
        &[step("Step_SubEvent_GetSwordBigGoron")],
        &[],
        &["Weapon_Sword_Biggoron"],
    ),
    side("masks", "Masks", &[step("Step_SubEvent_MaskSalesman")], &[], &[]),
    side("scarecrow", "Scarecrow", &[step("Step_SubEvent_GetScarecrow")], &[], &[]),
    side("song_of_storms", "Song of Storms", &[step("Step_SubEvent_GetStormSong")], &[], &["Item_Melody_StormSong"]),
    side(
        "great_fairies",
        "Great Fairies",
        &[step("Step_Meet_GreatFairy")],
        &[],
        &[
            "Item_FairyBless_MP",
            "Item_FairyBless_MPDouble",
            "Item_FairyBless_DefenseDouble",
            "Item_DinFire",
            "Item_FaroreWind",
            "Item_NayruLove",
        ],
    ),
    side("fire_arrows", "Fire Arrows", &[step("Step_SubEvent_GetFireArrow")], &[], &["Item_Arrow_Fire"]),
    side("ice_arrows", "Ice Arrows", &[step("Step_SubEvent_GetIceArrow")], &[], &["Item_Arrow_Ice"]),
    side("gerudo_training_ground", "Gerudo Training Ground", &[], &["GerudoTrainingGround"], &[]),
    side("running_race", "Running race", &[step("Step_SubEvent_RunningRace")], &[], &[]),
    side("richard", "Richard (the dog)", &[step("Step_SubEvent_FindRichard")], &[], &[]),
    side("poe_hunting", "Poe hunting", &[step("Step_SubEvent_GhostShop")], &[], &["Item_Bottle"]),
    side("diving_game", "Diving game", &[step("Step_MiniGame_Diving")], &[], &[]),
    side("fishing", "Fishing", &[step("Step_MiniGame_Fishing")], &[], &[]),
    side("target_shooting", "Target shooting", &[step("Step_MiniGame_HitTarget")], &[], &[]),
    GroupDef {
        key: "boss_rush",
        label: "Boss rush",
        side: true,
        steps: &[step("Step_SubEvent_AllBossBattle")],
        areas: &[],
        words: &[],
        rewards: &[],
        shown: &["DreamWorld", "DreamBossStage", "Npc_Dream"],
    },
];

/// The actors placed in the maps that are collectibles: a Gold Skulltula, and a piece of heart lying in the world.
pub const SKULLTULA_ACTORS: &[&str] = &["Enemy_Skulltula_Gold"];
/// Pieces of heart: every placed actor whose name begins so (`Obj_Heart_Piece`, `Obj_Heart_Piece_Digging_Hole`, the
/// valley's own) or is one of [`HEART_ACTORS`].
pub const HEART_PREFIX: &str = "Obj_Heart_Piece";
/// Pieces of heart placed under other names (`HeartPieceAnchor`: a piece's map marker; one that names a reward's switch
/// is that reward's piece, read apart).
pub const HEART_ACTORS: &[&str] = &["Obj_GerudoValley_Heart_Piece", "HeartPieceAnchor"];

/// Pieces of heart and Gold Skulltulas are collectibles, not the story's: no group takes a flag whose name says one, or
/// a chest that gives one.
#[must_use]
pub fn collectible(name: &str) -> bool {
    const WORDS: [&str; 7] =
        ["HeartPiece", "Heart_Piece", "PieceOfHeart", "Skulltula_Gold", "GoldSkulltula", "Token_Gold", "Sta_Gold"];
    WORDS.iter().any(|w| name.contains(w))
}

/// The names of the flags a finished game leaves off (where Link is, a fight going on, a puzzle's reset), of a try that
/// went wrong (given up, lost, broken off: by their words, a side quest's) and of the talks had (`HaveTalked`: a
/// conversation's, not progress): no group sets them. The first checked on a finished save: what a dungeon's names with
/// these words hold there is off.
#[must_use]
pub fn transient(name: &str) -> bool {
    const WORDS: [&str; 35] = [
        "InBattle",
        "PlayerIs",
        "PlayerPos",
        "IsPlayerIn",
        "IsIn",
        "AreaCheck",
        "CameraInArea",
        "CorrectArea",
        "WasReset",
        "FightBegain",
        "NearThe",
        "_Near",
        "IsNear",
        "IsGoing",
        "OnLink",
        "OnPlayer",
        "_Playing",
        "IsBottom",
        "IsRightSide",
        "GiveUp",
        "AfterLose",
        "_Failure",
        "Diving_Dead",
        "CancelHandover",
        "CancelTutorial",
        "TutorialInterrupted",
        "IsActiveTutorial",
        "WaitTutorial",
        "isInCorner",
        "IsLPlayerIn",
        "IsPlayIn",
        "NGAreaIn",
        "IsLureDrop",
        "IsDawnOrDusk",
        "InCurrentPlay",
    ];
    name.starts_with("HaveTalked") || WORDS.iter().any(|w| name.contains(w))
}

/// Whether one of `name`'s parts (split at `_`, `.`, `[` and `]`) begins with `w` at a part's start.
fn has_part(name: &str, w: &str) -> bool {
    let b = name.as_bytes();
    let sep = |c: u8| matches!(c, b'_' | b'.' | b'[' | b']');
    let mut i = 0;
    while i < b.len() {
        if b[i..].starts_with(w.as_bytes()) {
            return true;
        }
        while i < b.len() && !sep(b[i]) {
            i += 1;
        }
        while i < b.len() && sep(b[i]) {
            i += 1;
        }
    }
    false
}

/// `name` begins with `word`, then `_`, `.` or its end.
fn begins_with_word(name: &str, word: &str) -> bool {
    name.strip_prefix(word).is_some_and(|rest| rest.is_empty() || rest.starts_with(['_', '.']))
}

/// A kept switch's group by its name: the first whose area or word it begins with; else the last group of a chapter its
/// name names (`SageOfWater_EscapeFromWaterTemple` is the Water Temple's, not the Ice Cavern's). An area's title card
/// seen (`IsVisitLocation.<area>`) is its dungeon's group's. `None`: no group's.
#[must_use]
pub fn group_of(name: &str) -> Option<usize> {
    if collectible(name) || transient(name) {
        return None;
    }
    if let Some(area) = name.strip_prefix("IsVisitLocation.") {
        return GROUPS.iter().position(|g| g.areas.contains(&area));
    }
    for (i, g) in GROUPS.iter().enumerate() {
        for area in g.areas {
            if begins_with_word(name, area) || name.starts_with(&format!("DungeonInfo.{area}.")) {
                return Some(i);
            }
        }
        if g.words.iter().any(|w| has_part(name, w)) {
            return Some(i);
        }
    }
    for (i, g) in GROUPS.iter().enumerate().rev() {
        for s in g.steps {
            let word = s.chapter.trim_start_matches("Step_");
            if name.contains(word) {
                return Some(i);
            }
            // (GetSwordBigGoron_...: a side quest's)
            if let Some(w) = word.strip_prefix("SubEvent_")
                && name.contains(w)
            {
                return Some(i);
            }
        }
    }
    None
}

/// The group whose maps' folder or shown words a name begins with (its rooms' state, a boss rush's records): its flags
/// listed with it, left as they are by its switch.
#[must_use]
pub fn shown_group(name: &str) -> Option<usize> {
    GROUPS.iter().position(|g| g.areas.iter().chain(g.shown).any(|w| begins_with_word(name, w)))
}

/// The group whose maps are in the `Banc/` folder `folder`.
#[must_use]
pub fn group_of_area(folder: &str) -> Option<usize> {
    GROUPS.iter().position(|g| g.areas.contains(&folder))
}

/// Whose a chest is: the group one of whose rewards it gives (`key`, the Inventory editor's name), wherever it stands,
/// else the group of its folder's maps; with it, whether it stands in that group's own maps. The Mirror Shield's chest
/// stands in the maps of the child's Spirit Temple (`DesertColossus`) and the Ice Arrows' in the Gerudo Training
/// Ground's: each is the part's that gives it. `None`: an overworld chest of no part's.
#[must_use]
pub fn group_of_chest(folder: &str, key: Option<&str>) -> Option<(usize, bool)> {
    let of = group_of_area(folder);
    let gives = |g: &GroupDef| key.is_some_and(|k| g.rewards.contains(&k));
    // (a reward two parts name: the folder's own before the first)
    if let Some(g) = of.filter(|&g| gives(&GROUPS[g])) {
        return Some((g, true));
    }
    GROUPS.iter().position(gives).map(|g| (g, false)).or(of.map(|g| (g, true)))
}

/// The Inventory editor's item (one had or not) a chest's drop is (`game_core::travel::INVENTORY_ITEMS`' spelling):
/// the drop itself, or `Item_X` as `Weapon_X`, `Armor_Adult_X` or `Armor_Child_X` (a chest gives `Item_Range_Bow`, the
/// editor knows `Weapon_Range_Bow`). `items` is the editor's list.
#[must_use]
pub fn chest_key(drop: &str, items: &[&str]) -> Option<String> {
    let mut spellings = vec![drop.to_owned()];
    if let Some(rest) = drop.strip_prefix("Item_") {
        for p in ["Weapon_", "Armor_Adult_", "Armor_Child_"] {
            spellings.push(format!("{p}{rest}"));
        }
    }
    spellings.into_iter().find(|s| items.contains(&s.as_str()))
}

/// The rupees, in the Inventory editor's list (`game_core::travel::RUPEE_ITEM`).
pub const RUPEES: &str = "PlayerStatus.CurrentRupee";

/// The seed for the business scrubs' plants, in 13 chests: a pouch content the Inventory editor has no row for.
pub const SCRUB_SEED: &str = "Item_ScrubBusinessSeed";

/// What a chest's drop gives that is an amount of a counted item (rupees, ammunition), by the drop's name: the
/// editor's item and how many (the game's own words for them: "Three Deku Nuts", "Five Bombs").
#[must_use]
pub fn chest_amount(drop: &str) -> Option<(&'static str, i32)> {
    Some(match drop {
        "TBox_Rupee_Green" => (RUPEES, 1),
        "TBox_Rupee_Blue" => (RUPEES, 5),
        "TBox_Rupee_Red" => (RUPEES, 20),
        "TBox_Rupee_Purple" => (RUPEES, 50),
        "TBox_Rupee_Gold" => (RUPEES, 200),
        "TBox_DekuNutBundle" => ("Item_DekuNut", 3),
        "Item_DekuStickBundle_Small" => ("Item_DekuStick", 3),
        "Item_BombBundle_Small" => ("Item_Bomb", 5),
        "Item_BombchuBundle_Small" => ("Item_Bombchu", 5),
        "TBox_ArrowBundle_Medium" => ("Item_Arrow_Normal", 10),
        "TBox_ArrowBundle_Large" => ("Item_Arrow_Normal", 30),
        SCRUB_SEED => (SCRUB_SEED, 1),
        _ => return None,
    })
}

/// What a chest's drop of a dungeon's gives: its `DungeonInfo.<dungeon>.` flag's name's end and its kind (a small key
/// counted, the others had).
#[must_use]
pub fn chest_dungeon(drop: &str) -> Option<(&'static str, bool)> {
    Some(match drop {
        "Item_Dungeon_SmallKey" => ("SmallKeyNum", true),
        "Item_Dungeon_BossKey" => ("IsGetBossKey", false),
        "Item_Dungeon_Map" => ("IsGetMap", false),
        "Item_Dungeon_Compass" => ("IsGetCompass", false),
        _ => return None,
    })
}

/// What a prize gives: one of the Inventory editor's items had, an amount of a counted one (a bottle: one more), or the
/// next of an upgrade's sizes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PrizeOf {
    /// An item, had.
    Have(&'static str),
    /// An amount of a counted item.
    Count(&'static str, i32),
    /// The next size above the one Link has, of these in order (the game's flows give the next one, whichever).
    Upgrade(&'static [&'static str]),
}

/// The quivers, smallest first.
pub const QUIVERS: &[&str] = &["Item_Quiver_Small", "Item_Quiver_Medium", "Item_Quiver_Large"];
/// The Deku Seed bullet bags.
pub const BULLET_BAGS: &[&str] = &["Item_BulletBag_Small", "Item_BulletBag_Medium", "Item_BulletBag_Large"];
/// The bomb bags.
pub const BOMB_BAGS: &[&str] = &["Item_BombBag_Small", "Item_BombBag_Medium", "Item_BombBag_Large"];
/// What holds Deku Sticks.
pub const STICK_BAGS: &[&str] = &["Item_StickBag_Small", "Item_StickBag_Medium", "Item_StickBag_Large"];
/// What holds Deku Nuts.
pub const NUT_BAGS: &[&str] = &["Item_NutBag_Small", "Item_NutBag_Medium", "Item_NutBag_Large"];

/// The items that bring the first of an upgrade's sizes: the Bow its quiver, the Slingshot its bullet bag, and the first
/// Bomb Bag itself. The prizes give the bigger ones, which are of no use without it.
pub const LINES: &[(&str, &[&str])] =
    &[("Weapon_Range_Bow", QUIVERS), ("Weapon_Range_SlingShot", BULLET_BAGS), ("Item_BombBag_Small", BOMB_BAGS)];

/// The chapters the game's opening moves on before Link is given control, and the step it leaves each at: a new game
/// starts there, so a part reads not done at it or before, and set not done goes back to it, not to before the opening.
/// The repository's new game holds them (`assets/saves/kokiri-start`, a test reads it).
pub const OPENING: &[(&str, &str)] = &[("Step_Meet_DekuTree", "Step01")];

/// The upgrades that hold ammunition, and what they hold. The first of it brings the smallest size with it.
pub const HOLDS: &[(&[&str], &[&str])] = &[
    (QUIVERS, &["Item_Arrow_Normal"]),
    (BULLET_BAGS, &["Item_DekuSeed"]),
    (BOMB_BAGS, &["Item_Bomb", "Item_Bombchu"]),
    (STICK_BAGS, &["Item_DekuStick"]),
    (NUT_BAGS, &["Item_DekuNut"]),
];

/// The upgrades whose first size may come from no switch: Link finds sticks and nuts all over Hyrule, so one he has may be
/// his own however it came. Never taken with a bundle. The others' come from an item, a prize or a chest alone.
pub const FOUND: &[&[&str]] = &[STICK_BAGS, NUT_BAGS];

/// An item of no use without another that has no chest of its own.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Need {
    /// The upgrade that holds it.
    pub of: &'static [&'static str],
    /// What it needs.
    pub item: &'static str,
    /// The story's chapter that gives that, and the step it is given at.
    pub given: (&'static str, &'static str),
}

/// Bombs need the Goron's Bracelet: seen in the game, the item button takes none out of the bag while Link has no strength
/// (the Silver Gauntlets alone do as well; in play the bracelet comes first). Darunia gives it, in the story alone.
pub const NEEDS: &[Need] =
    &[Need { of: BOMB_BAGS, item: "Item_Gauntlet_Goron", given: ("Step_Get_StoneOfFire", "DodongoCavernOpne") }];

/// The prizes no chest gives: a switch the game sets as it hands an item over (a mini-game won, a reward of tokens), and
/// what it gives. Read from the event flows: the switch set next to the hand-over of the item (`NpcCommon_HandOver_*`'s
/// `ReveiveItem`, `GetInEvent_*`'s `ActorName`, the Skulltula House's `TakenRewardActor`). Ticked, its row gives it;
/// unticked, takes it back. Left out: the consumables' bundles (Bombchu Bowling's first prize, the 40 tokens'), and the
/// pieces of heart (the maps' markers name those: `HeartPieceAnchor`).
pub const PRIZES: &[(&str, PrizeOf)] = &[
    // (the cucco lady's, Talon's: a bottle, empty or with milk in it)
    ("MiniGame_CatchCucco_IsCompleted", PrizeOf::Count("Item_Bottle", 1)),
    ("IsClear_Minigame_FindOutCucco", PrizeOf::Count("Item_Bottle", 1)),
    ("MiniGame_Diving_Cleared", PrizeOf::Have("Item_Scale_Silver")),
    ("MiniGame_Fishing_GetGoldScale", PrizeOf::Have("Item_Scale_Gold")),
    ("MiniGame_HitTarget_HrlCity_Get_BulletBag", PrizeOf::Upgrade(BULLET_BAGS)),
    ("LostWood_HitTargetOfDekuScrub_FirstClear", PrizeOf::Upgrade(BULLET_BAGS)),
    ("MiniGame_HitTarget_Kakariko_Get_Quiver", PrizeOf::Upgrade(QUIVERS)),
    ("MiniGame_HorseBackArchery_Get_Quiver", PrizeOf::Upgrade(QUIVERS)),
    // (the second win's: the first gives Bombchus, the third the piece of heart)
    ("MiniGame_BombchuBowling_ClearSecondTime", PrizeOf::Upgrade(BOMB_BAGS)),
    ("GoronCity_GetBombBag_fromGoron006", PrizeOf::Upgrade(BOMB_BAGS)),
    ("LostWood_ScrubForestStage_SkullMaskEventLaunched", PrizeOf::Upgrade(STICK_BAGS)),
    ("LostWood_ScrubForestStage_TrueMaskEventLaunched", PrizeOf::Upgrade(NUT_BAGS)),
    ("KakarikoVillage_GatheringTokenGold_GetReward10", PrizeOf::Have("Item_Wallet_Medium")),
    ("KakarikoVillage_GatheringTokenGold_GetReward20", PrizeOf::Have("Item_AgonyStone")),
    ("KakarikoVillage_GatheringTokenGold_GetReward30", PrizeOf::Have("Item_Wallet_Large")),
];

/// The counted items of the editor's list: a chest that gives one of these gives an amount, not a thing Link has or not
/// (no chest of the story's).
pub const COUNTED: &[&str] = &[
    "Item_DekuStick",
    "Item_DekuNut",
    "Item_Bomb",
    "Item_Bombchu",
    "Item_DekuSeed",
    "Item_Arrow_Normal",
    "Item_MagicBean",
    "Item_Token_Gold",
    "Item_Bottle",
];

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::{BTreeMap, BTreeSet};

    /// The chapters' steps in order, as the Progress window's catalogue (the crate `progress`, written by hand) has
    /// them: its effects' `step <chapter> <value> <order>`.
    fn tracked() -> BTreeMap<&'static str, Vec<&'static str>> {
        let mut out = BTreeMap::new();
        for effect in progress::SOURCE.lines().filter_map(|l| l.split('\t').nth(8)).flat_map(|e| e.split(';')) {
            let w: Vec<&str> = effect.split_whitespace().collect();
            if let ["step", chapter, _, order] = w[..] {
                out.insert(chapter, order.split(',').collect());
            }
        }
        out
    }

    /// What the window's catalogue gives at a step of a chapter, short of its last: (chapter, step, item). Its effects are
    /// in order, `from <chapter> <step>` opening a step and `set IsGet.<item> 1` under it. (What it sets at a chapter's
    /// end is whatever the whole chapter gives, and says no step.)
    fn given() -> Vec<(&'static str, &'static str, &'static str)> {
        let mut out = Vec::new();
        for effects in progress::SOURCE.lines().filter_map(|l| l.split('\t').nth(8)) {
            let mut at = None;
            for e in effects.split(';') {
                let w: Vec<&str> = e.split_whitespace().collect();
                match w[..] {
                    ["from", chapter, step, _] => at = (step != "Complete").then_some((chapter, step)),
                    ["set", flag, "1"] => {
                        if let (Some((chapter, step)), Some(item)) = (at, flag.strip_prefix("IsGet.")) {
                            out.push((chapter, step, item));
                        }
                    }
                    _ => {}
                }
            }
        }
        out
    }

    #[test]
    fn what_an_item_needs_is_given_where_the_window_says() {
        for n in NEEDS {
            let (chapter, step) = n.given;
            let gives = |&(c, s, item): &(&str, &str, &str)| {
                (c, s) == (chapter, step) && item.rsplit('_').next() == n.item.rsplit('_').next()
            };
            assert!(given().iter().any(gives), "{}: {chapter} {step}", n.item);
            assert!(GROUPS.iter().any(|g| g.rewards.contains(&n.item)), "{}: a part's reward", n.item);
            assert!(HOLDS.iter().any(|(sizes, _)| *sizes == n.of));
        }
    }

    /// A new game, as the repository keeps it for the Test Farm (made from the game's own autosave the moment Link is
    /// given control): each chapter a part moves is where a new game starts it, or at its step in [`OPENING`].
    #[test]
    fn a_new_game_has_each_parts_chapter_at_its_start_or_where_the_opening_leaves_it() {
        let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../../../assets/saves/kokiri-start/slot_00/progress.sav");
        let d = std::fs::read(path).unwrap_or_else(|e| panic!("{path}: {e}"));
        let save = progress::Save::read(&d).expect("a save of the game's format");
        let tracked = tracked();
        let mut seen = BTreeSet::new();
        for chapter in GROUPS.iter().flat_map(|g| g.steps).map(|s| s.chapter) {
            let Some(order) = tracked.get(chapter) else { continue };
            let now = save.values.get(&progress::hash(chapter.as_bytes())).expect("every chapter is in a save");
            let step = order.iter().find(|s| progress::hash(s.as_bytes()) == *now).expect("one of its steps");
            let opening = OPENING.iter().find(|(c, _)| *c == chapter).map(|&(_, s)| s);
            if opening.is_some() {
                seen.insert(chapter);
            }
            assert!(
                ["NotReady", "Ready"].contains(step) || opening == Some(*step),
                "{chapter} at {step} on a new game: in OPENING, or a part starts it"
            );
        }
        assert_eq!(seen.len(), OPENING.len(), "each of OPENING is a part's chapter");
    }

    /// The two catalogues are kept apart (docs/dev/reference/debug-progress.md); what both name, the story's and the
    /// quests' chapters and where they end, must agree. The window moves whole chapters, so it says where one ends (its
    /// last step) and, for some, at which step an item of a part's is given; where else a part cuts a chapter is this
    /// table's own ([`CUTS`]).
    #[test]
    fn the_parts_agree_with_the_progress_windows_catalogue() {
        let tracked = tracked();
        // (each chapter's parts in order: where each ends, and the part)
        let mut ends: BTreeMap<&str, Vec<(usize, &GroupDef)>> = BTreeMap::new();
        let mut cuts = Vec::new();
        let mut ours = BTreeSet::new();
        for g in GROUPS {
            for s in g.steps {
                ours.insert(s.chapter);
                if let Some(to) = s.to {
                    cuts.push((s.chapter, to, g.key));
                }
                let Some(order) = tracked.get(s.chapter) else { continue };
                let to = s.to.unwrap_or("Complete");
                let at = order.iter().position(|&o| o == to);
                let at = at.unwrap_or_else(|| panic!("{}: {} has no step {to} there: {order:?}", g.key, s.chapter));
                ends.entry(s.chapter).or_default().push((at, g));
            }
        }
        for (chapter, ends) in &ends {
            assert!(ends.is_sorted_by(|a, b| a.0 < b.0), "{chapter}: a part ends not past the part before it");
            assert_eq!(ends.last().map(|e| e.0 + 1), Some(tracked[chapter].len()), "{chapter}: its last part ends it");
        }
        // (an item the window gives on the way to a step is a reward of the part that step is in)
        let mut checked = BTreeSet::new();
        for (chapter, step, item) in given() {
            let Some(ends) = ends.get(chapter).filter(|e| e.len() > 1) else { continue };
            let at = tracked[chapter].iter().position(|&o| o == step).expect("a step of its own order");
            let Some(owner) = ends.iter().find(|(_, g)| g.rewards.contains(&item)) else { continue };
            let part = ends.iter().find(|(to, _)| at <= *to).expect("the last part ends the chapter");
            assert_eq!(owner.1.key, part.1.key, "{item} is given at {chapter}'s {step}, in that part");
            checked.insert((chapter, item));
        }
        assert_eq!(
            checked.into_iter().collect::<Vec<_>>(),
            [
                ("Step_DoorOfTime", "Item_ZeldaLetter"),
                ("Step_SageOfShadow", "Item_Melody_ShadowNocturne"),
                ("Step_SageOfWater", "Armor_Adult_Zora"),
                ("Step_SageOfWater", "Item_Melody_WaterSerenade"),
            ],
            "the items that say where a cut is"
        );
        assert_eq!(cuts, CUTS, "a cut moved, added or gone: check it in the game, then change it here too");
        let only =
            |a: &BTreeSet<&'static str>, b: &BTreeSet<&'static str>| a.difference(b).copied().collect::<Vec<_>>();
        let theirs: BTreeSet<&str> = tracked.keys().copied().collect();
        // (a chapter added to one is added to the other, or here)
        assert_eq!(only(&theirs, &ours), THEIRS_ALONE, "the window tracks these, no part moves them");
        assert_eq!(only(&ours, &theirs), OURS_ALONE, "a part moves these, the window has no step of them");
    }

    /// Where a part ends before its chapter does. The window has no such cuts, so the test can only hold them still: each
    /// was read from where the game uses the step ([`GROUPS`]), and one changed is to be read there again.
    const CUTS: [(&str, &str, &str); 6] = [
        ("Step_DoorOfTime", "Step02", "hyrule_castle"),
        ("Step_DoorOfTime", "Step05", "ocarina_of_time"),
        ("Step_SageOfWater", "Step05", "ice_cavern"),
        ("Step_SageOfShadow", "GetGlassTruth", "bottom_of_the_well"),
        ("Step_SageOfSpirit", "Step03", "gerudo_fortress"),
        ("Step_SageOfSpirit", "Step07_00", "spirit_temple_child"),
    ];

    /// Chapters of the window's lines that no part moves: on the pages of the flags no part lists, with their
    /// steps to pick from.
    const THEIRS_ALONE: [&str; 8] = [
        "Step_MiniGame_DampeRace",
        "Step_MiniGame_DiggingHole",
        "Step_MiniGame_FrogTenors",
        "Step_Minigame_CatchCucco",
        "Step_Minigame_FindOutCucco",
        "Step_SageOfLight",
        "Step_SubEvent_GetGlassTruth",
        "Step_SubEvent_GetMelodySun",
    ];
    /// Chapters of the side quests whose lines in the window read a switch instead.
    const OURS_ALONE: [&str; 4] =
        ["Step_MiniGame_Diving", "Step_MiniGame_Fishing", "Step_MiniGame_HitTarget", "Step_SubEvent_RunningRace"];

    fn named(name: &str) -> Option<&'static str> {
        group_of(name).map(|g| GROUPS[g].key)
    }

    #[test]
    fn a_flag_goes_to_its_area_its_words_or_its_chapter() {
        assert_eq!(named("ForestTemple_OpenDoor_01"), Some("forest_temple"));
        assert_eq!(named("DungeonInfo.ForestTemple.IsGetMap"), Some("forest_temple"));
        assert_eq!(named("ForestTempleX_Door"), None, "a word, not a beginning");
        assert_eq!(named("HavePlayedEvent.Dm_PhantomGanon_Start"), Some("forest_temple"), "the boss's word");
        assert_eq!(named("SageOfWater_EscapeFromWaterTemple"), Some("water_temple"), "the chapter's last group");
        assert_eq!(
            named("GetSwordBigGoron_TalkedToKing"),
            Some("biggorons_sword"),
            "a side quest's, without SubEvent_"
        );
        assert_eq!(named("IsVisitLocation.ForestTemple"), Some("forest_temple"));
        assert_eq!(named("IsVisitLocation.KokiriForest"), None, "an overworld area's title card");
    }

    #[test]
    fn collectibles_places_fights_and_talks_are_no_groups() {
        assert_eq!(named("ForestTemple_HeartPiece_01"), None);
        assert_eq!(named("ForestTemple_IsInBattle"), None);
        assert_eq!(named("HaveTalked_ForestTemple_Saria"), None);
        assert_eq!(shown_group("ForestTemple_IsInBattle").map(|g| GROUPS[g].key), Some("forest_temple"));
        assert_eq!(shown_group("DreamWorld_Record_Gohma").map(|g| GROUPS[g].key), Some("boss_rush"));
    }

    #[test]
    fn a_chest_is_the_parts_whose_reward_it_gives_before_its_maps() {
        let of = |folder, key| group_of_chest(folder, key).map(|(g, own)| (GROUPS[g].key, own));
        assert_eq!(of("DesertColossus", Some("Weapon_Shield_Mirror")), Some(("spirit_temple_adult", false)));
        assert_eq!(of("DesertColossus", Some("Armor_Adult_Gauntlet_Silver")), Some(("spirit_temple_child", true)));
        assert_eq!(of("GerudoTrainingGround", Some("Item_Arrow_Ice")), Some(("ice_arrows", false)));
        assert_eq!(of("GerudoTrainingGround", None), Some(("gerudo_training_ground", true)));
        assert_eq!(of("ForestTemple", Some("Weapon_Range_Bow")), Some(("forest_temple", true)), "no part's reward");
        assert_eq!(of("KokiriForest", Some("Weapon_Sword_Kokiri")), Some(("deku_tree", false)));
        assert_eq!(of("KokiriForest", None), None);
    }

    #[test]
    fn a_try_gone_wrong_is_no_parts_to_set() {
        for name in [
            "GetSwordBigGoron_Step04_GiveUp",
            "GetSwordBigGoron_CancelHandover_Hylian_049",
            "MiniGame_Diving_Dead",
            "MiniGame_Fishing_TutorialInterrupted",
            "SubEvent_RunningRace_NGAreaIn",
        ] {
            assert!(transient(name), "{name}");
        }
        for name in
            ["FireTemple_Room10_KeeseDead_01", "MiniGame_Fishing_CompletedTutorial", "MiniGame_Fishing_IsCatchLoach"]
        {
            assert!(!transient(name), "{name}");
        }
    }

    #[test]
    fn a_chests_drop_is_spelled_as_the_inventory_editor_spells_it() {
        let items = ["Weapon_Range_Bow", "Item_Hookshot", "Armor_Adult_HeavyBoot"];
        assert_eq!(chest_key("Item_Range_Bow", &items).as_deref(), Some("Weapon_Range_Bow"));
        assert_eq!(chest_key("Item_Hookshot", &items).as_deref(), Some("Item_Hookshot"));
        assert_eq!(chest_key("Item_HeavyBoot", &items).as_deref(), Some("Armor_Adult_HeavyBoot"));
        assert_eq!(chest_key("Item_Rupee_Red", &items), None);
    }

    #[test]
    fn every_groups_key_is_its_own() {
        let mut keys: Vec<_> = GROUPS.iter().map(|g| g.key).collect();
        keys.sort_unstable();
        keys.dedup();
        assert_eq!(keys.len(), GROUPS.len());
        assert!(GROUPS.iter().all(|g| g.steps.len() <= 2));
    }
}
