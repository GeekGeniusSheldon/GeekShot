// The ring's text for Quick Note's action: a label of the game's own message file of the action ring's commands
// (LayoutMsg/DoCommand_00.msbt), in every language, so the ring draws it as it draws "Talk" or "Check".
import { text } from "longshot/content";

text({ file: "LayoutMsg/DoCommand_00.msbt", label: "QuickNote_Read", text: { en: "Read", fr: "Lire", de: "Lesen" } });
