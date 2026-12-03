// Skip title screen's fixed parts: its settings' keys and the opening's events (main.ts uses them; the tests check
// them without the game).

/** The setting's key: the Gameplay tab's row, as longshot_options.ini holds it. */
export const KEY = "skip_title_screen";
/** Skip opening's key (the Insert menu's row; HOS_OPT_SKIP_OPENING was its number). */
export const OPENING_KEY = "skip_opening";
/** The opening's two events, skipped with Skip opening on. */
export const OPENING_EVENTS = ["Opening_Introduction", "Opening_LoadingKokiriForest"] as const;
