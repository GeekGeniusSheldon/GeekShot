// Quick Note: "Read" on the game's action ring, on the Switch's Y, while Link is in play; pressing Y reads a note.
// The example of the action ring (docs/modding/ui.md, "The game's action ring"):
//
//  - showActionPrompt(button, command) puts a command on the ring while the handle is held: the ring draws it as its
//    own (the place the player's controls give the button, the player's button icons, the text in their language), and
//    opens itself for it where the game shows no ring;
//  - the command is the mod's own label, added to the ring's message file by the content module (src/content.ts);
//  - the prompt is only a picture: the press is the mod's to take, with an input filter that takes Y from the game
//    while the prompt shows (so Link does not use his Y item), and reads it;
//  - a game build whose ring cannot show a mod's prompt throws NotAvailableError: there the mod leaves Y to the game,
//    since a press the player cannot see a prompt for is not the mod's to take.
//
// Everything is released when Link leaves play (a menu, a cutscene) and when the mod stops.

import { NotAvailableError, type Handle, type Subscription } from "longshot";
import game, { update } from "longshot/game";
import { pad } from "longshot/input";
import log from "longshot/log";
import { notify, showActionPrompt } from "longshot/ui";

const NOTE = "The Great Deku Tree wants to see you.";

let prompt: Handle | null = null;
let filter: Subscription | null = null;
let wasDown = false;
let noRing = false;

function show(): void {
  try {
    prompt = showActionPrompt("Y", "QuickNote_Read");
  } catch (err) {
    if (!(err instanceof NotAvailableError))
      throw err;
    noRing = true;
    log.info("quick note: this game build's action ring cannot show the note's prompt; Y stays the game's");
    return;
  }
  filter = pad.intercept((draft) => {
    const down = draft.buttons.y;
    draft.buttons.y = false;          // (Y is the note's while the prompt shows)
    if (down && !wasDown) {
      notify(NOTE);
      log.info(`note read: ${NOTE}`);
    }
    wasDown = down;
  });
}

function hide(): void {
  filter?.off();
  prompt?.release();
  filter = null;
  prompt = null;
  wasDown = false;
}

update.on(() => {
  const inPlay = game.state().mode === "play";
  if (inPlay && !prompt && !noRing)
    show();
  else if (!inPlay && prompt)
    hide();
});
