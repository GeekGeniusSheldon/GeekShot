//! `game.pauseMenu` (permission `ui.pausemenu`): a mod's button on the pause menu's System page, over
//! [`game_core::pause_buttons`], whose sites make it as the page is made and note its presses; the services' frame
//! hands each to its button's `pressed`.

use game_core::pause_buttons;
use game_sites::MainThread;

use crate::bindings::{
    EventId, GameMode, GamePauseMenuApi, HandleType, PauseMenuButtonApi, PauseMenuButtonOptions, PauseMenuPress,
};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::script::ScriptHost;
use crate::value::{Handle, ToValue};

use super::Services;
use super::slots::Slots;

/// The mods' buttons.
pub(crate) struct PauseMenuService {
    buttons: Slots<LiveKey>,
    /// Each button's key in the game side, whose it is, and its handle.
    keys: Vec<(u64, ModId, Handle)>,
}

impl Default for PauseMenuService {
    fn default() -> Self {
        Self { buttons: Slots::new(HandleType::PauseMenuButton, pause_buttons::SLOTS), keys: Vec::new() }
    }
}

/// The game side's key of a handle (never 0: a handle's generation never is).
fn key_of(h: Handle) -> u64 {
    u64::from(h.id) << 32 | u64::from(h.generation)
}

impl Services {
    /// The presses since the last frame, each to its button.
    pub(crate) fn pause_menu_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        // (with no button now, still run: the host is told where the cursor is)
        let playing = self.game_mode() == GameMode::Play;
        let pressed = pause_buttons::frame(playing);
        let frame = self.frame_no();
        for key in pressed {
            let h = self.pause_menu.get_mut().keys.iter().find(|k| k.0 == key).map(|k| k.2);
            if let Some(h) = h {
                let payload = PauseMenuPress { frame }.to_value();
                scripts.fire_handle(main, self, EventId::PauseMenuButtonPressed as u16, h, &payload);
            }
        }
    }

    /// A button taken away: its live effect's key, if it was there.
    fn pause_button_give(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        let mut p = self.pause_menu.borrow_mut();
        let live = p.buttons.remove(id, h)?;
        p.keys.retain(|k| k.2 != h);
        pause_buttons::remove(key_of(h));
        Some(live)
    }
}

/// A button's text, checked.
fn label_ok(label: &str) -> ApiResult<()> {
    if label.is_empty() || label.len() > pause_buttons::LABEL_MAX || label.chars().any(char::is_control) {
        return Err(ApiError::argument(format!(
            "a pause menu button's label is one line of 1 to {} bytes",
            pause_buttons::LABEL_MAX
        )));
    }
    Ok(())
}

impl GamePauseMenuApi for Services {
    fn add_button(&self, cx: &mut CallCx<'_>, options: &PauseMenuButtonOptions) -> ApiResult<Handle> {
        let main = cx.main()?;
        let label = &options.label;
        label_ok(label)?;
        let id = cx.mod_id.clone();
        let h = {
            let mut p = self.pause_menu.borrow_mut();
            if p.keys.iter().any(|k| k.1 == id) {
                return Err(ApiError::limit("a mod may have 1 button on the pause menu"));
            }
            let full = || {
                ApiError::limit(format!(
                    "the pause menu has room for {} of the mods' buttons, and they are taken",
                    pause_buttons::SLOTS
                ))
            };
            let h = p.buttons.insert(&id, LiveKey::default()).ok_or_else(full)?;
            if !pause_buttons::add(key_of(h), label) {
                p.buttons.remove(&id, h);
                return Err(full());
            }
            p.keys.push((key_of(h), id.clone(), h));
            h
        };
        let owner = id.clone();
        let live = self.live_add(main, &id, "a button on the pause menu (game.pauseMenu)".into(), move |s, _| {
            s.pause_button_give(&owner, h);
        });
        if let Some(k) = self.pause_menu.borrow_mut().buttons.get_mut(&id, h) {
            *k = live;
        }
        Ok(h)
    }
}

impl PauseMenuButtonApi for Services {
    fn set_visible(&self, cx: &mut CallCx<'_>, button: Handle, visible: bool) -> ApiResult<()> {
        cx.main()?;
        if self.pause_menu.borrow().buttons.get(cx.mod_id, button).is_some() {
            pause_buttons::show(key_of(button), visible);
        }
        Ok(())
    }

    fn set_label(&self, cx: &mut CallCx<'_>, button: Handle, label: &str) -> ApiResult<()> {
        cx.main()?;
        label_ok(label)?;
        if self.pause_menu.borrow().buttons.get(cx.mod_id, button).is_some() {
            pause_buttons::relabel(key_of(button), label);
        }
        Ok(())
    }

    fn release(&self, cx: &mut CallCx<'_>, button: Handle) -> ApiResult<()> {
        cx.main()?;
        if let Some(live) = self.pause_button_give(cx.mod_id, button) {
            self.live_end(live);
        }
        Ok(())
    }
}
