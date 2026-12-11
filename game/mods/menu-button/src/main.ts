// A button on the game's pause menu that opens the Longshot menu (the Insert menu).
import { pauseMenu } from "longshot/game";
import { tGame } from "longshot/i18n";
import settings, { changed } from "longshot/settings";
import { open } from "longshot/settings-host";

// (in the game's language, as the buttons around it, whatever the Menu language: the game's font draws it, and has that
// language's letters. It changes only with a restart)
const button = pauseMenu.addButton({ label: tGame("Longshot Options") });
button.pressed.on(() => open());
// (Debug's Developer page: the button hidden or shown, at once)
const show = () => button.setVisible(settings.get("pause_menu_button") === true);
show();
changed.on("pause_menu_button", show);
