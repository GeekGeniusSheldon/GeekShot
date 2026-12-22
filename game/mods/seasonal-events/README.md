# Seasonal events

Turns Longshot's events for the time of year on within their dates, and lets a player turn each off.

- **Dates:** `src/events.ts` lists each event, its dates (a month and day to a month and day, both included, over the new
  year if need be) and its welcome. Christmas is 24 and 25 December.
- **Live flags:** each event has a hidden setting its own mods read (`christmas_live`, read by `system/christmas`
  through `reads`): on within its dates while the event's switch is on. Its mod stands down
  while it is off. It is kept in the options file, so a start-up content module reads the last run's value.
- **Settings:** each event has its own switch (**Christmas**, `christmas_event`, on), the first row under its heading on
  the **Seasonal events** page (`seasonal_events_page` in the menu's `layout.ts`, opened from the Gameplay tab all year);
  the event's mod places its rows after it. Within the event's dates (the hidden `christmas_dates`) the same switch is
  also the Gameplay tab's first row: `christmas_event_now`, kept for the run and in step with the first. The event's own mod
  has it on its page too (`christmas_enabled` of `system/christmas`; each mod reads the other's). **Seasonal
  events: pretend the date is** (`mock_now`, the Developer page) reads the dates by another time: `2026-12-25` or
  `2026-12-25 18:00`, in the PC's time zone.
- **Welcome:** each live event's welcome shows once a run, at the top of the HUD for 10 seconds. The events whose welcome
  has shown are kept in a setting kept for the run (`welcomed`), so a map change or a reload of the mod does not show it
  again. Its text is in `strings/`, in the thirteen languages.
- **Permissions:** `state.read` (whether the game is in play, for the welcome), `ui.hud` (the welcome) and `settings.read`
  (the switch on the event's own mod's page).

The mod never switches another mod on or off: each mod's own switch on the Mods tab stays the player's.

To check it in the game: set the date to `2026-12-24`, then to `2026-12-26` and back, and see the
Gameplay row and the Christmas snow, lights and props go and come back; turn Christmas off and on, there and on
the Seasonal events page; change maps and
see the welcome once.
