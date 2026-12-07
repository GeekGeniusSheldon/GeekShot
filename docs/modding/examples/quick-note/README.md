# Quick Note

Shows **Read** on the game's own action ring, on the Switch's Y, while Link is in play; pressing Y reads a note. The
example of [the game's action ring](../../ui.md#the-games-action-ring-showactionprompt):

- `showActionPrompt("Y", "QuickNote_Read")` (`longshot/ui`, `ui.hud`) puts the command on the ring while the handle is
  held. The ring draws it as its own: where the player's controls put Y on the ring, with their button icons, in their
  language. Where the game shows no ring (nothing to talk to or check), the ring opens for it.
- The command is the mod's own: `src/content.ts` adds the label `QuickNote_Read` to the ring's message file
  (`LayoutMsg/DoCommand_00.msbt`) in every language with `longshot/content`'s `text` (`content.add`).
- The prompt is only a picture, so the press is the mod's to take: an input filter (`pad.intercept`, `input.write`)
  takes Y from the game while the prompt shows, so Link does not use his Y item, and reads the press.
- Out of play (a menu, a cutscene, the title) the prompt and the filter are released, so the ring and Y are the
  game's again; both go anyway when the mod stops.

```sh
Longshot.exe mod test docs/modding/examples/quick-note
```
