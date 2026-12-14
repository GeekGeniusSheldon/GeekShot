//! The content stage's runtime: a mod's content module (mod.toml's `"content"`) run once while the game starts,
//! before the game opens its first file (Modding API spec 6.2; the C's `modrt_create_content`). The runtime is made in
//! the content context (`api::Context::Content`): it imports `longshot`, `longshot/log`, `longshot/content`,
//! `longshot/settings`, `longshot/files` and its mod's own files, and nothing else (`crate::modules`). No main thread
//! is lent (the stage runs on the host's main thread before the game's first instruction), only the services, as a
//! worker's are: a call that needs the game is a `ContextError`. The runtime is let go once its entry ran.

use std::sync::Arc;

use api::bindings::ApiServices;
use api::call::Settlements;
use api::script::{ContentModule, ContentRunner};
use api::services::Services;

use crate::engine::{Limits, RuntimeHost};
use crate::limits::ENTRY_NS;
use crate::natives::NativeSpec;
use crate::runtime::{ServiceHooks, Shared};

/// The content stage's engine: each module run in a runtime of its own over the generated tables.
pub struct ContentModules {
    tables: &'static crate::bind::tables::Tables,
    natives: &'static [NativeSpec],
    limits: Limits,
}

impl ContentModules {
    /// The engine over the generated tables, with the services' native members (the game's: [`crate::NATIVES`]).
    #[must_use]
    pub fn new(natives: &'static [NativeSpec]) -> Self {
        Self { tables: crate::bind::tables::tables(), natives, limits: Limits::default() }
    }

    #[cfg(test)]
    fn over(tables: &'static crate::bind::tables::Tables) -> Self {
        Self { tables, natives: &[], limits: Limits::default() }
    }
}

impl ContentRunner for ContentModules {
    fn run(&mut self, services: &Services, m: &ContentModule<'_>) -> Result<(), String> {
        let shared = Shared::new(self.tables, self.natives, Box::new(ServiceHooks), Arc::new(Settlements::default()));
        let host = RuntimeHost {
            id: m.id.clone(),
            label: format!("{} (content module {})", m.id, m.module),
            root: m.root.to_path_buf(),
            context: api::Context::Content,
            system: m.system,
            heap: None,
        };
        let thunks: &dyn ApiServices = services;
        shared.full.lend(services, || {
            shared.services.lend(thunks, || {
                let state = crate::runtime::make(host, &self.limits, &shared).map_err(|e| e.to_string())?;
                let ran = state.run_entry(m.module, ENTRY_NS);
                let ran = match ran {
                    Ok(()) if state.stopped.get() => Err(state.stop_why.borrow().clone()),
                    r => r,
                };
                state.cx.update_stack_top();
                state.destroy();
                ran
            })
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use api::ModId;

    fn module_dir(test: &str, files: &[(&str, &str)]) -> std::path::PathBuf {
        let dir = std::env::temp_dir().join(format!("longshot-content-{test}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        for (name, text) in files {
            let p = dir.join(name);
            std::fs::create_dir_all(p.parent().unwrap()).unwrap();
            std::fs::write(p, text).unwrap();
        }
        dir
    }

    fn services() -> Services {
        host_sys::fake::reset();
        Services::for_tests(Arc::new(api::disk::MemDisk::new()))
    }

    fn granted(s: &mut Services, id: &ModId, perms: &[&str]) {
        s.perms.get_mut().started(id.as_str(), api::perms::Grants::from_names(perms.iter().copied()));
    }

    #[test]
    fn a_content_module_declares_an_item_into_the_stage() {
        let dir = module_dir(
            "item",
            &[(
                "content.js",
                "import { item } from 'longshot/content';\n\
                 import { info } from 'longshot/log';\n\
                 const name = item({ id: 'boots', from: 'Item_Boots_Iron' });\n\
                 info('declared ' + name);\n",
            )],
        );
        let mut s = services();
        let id = ModId::new("mooki/boots");
        granted(&mut s, &id, &["content.add"]);
        s.content_begin(&id, "", false);
        let m = ContentModule { id: &id, root: &dir, module: "content.js", system: false };
        let r = ContentModules::new(crate::NATIVES).run(&s, &m);
        assert_eq!(r, Ok(()));
        let c = s.content_end().expect("the stage's declarations");
        let e = c.entries().next().expect("the item");
        assert_eq!((e.kind.name(), e.id), ("item", "boots"));
        assert_eq!(s.content_resolve(&id, ":boots").as_deref(), Some(e.name));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_content_module_imports_no_game_module_and_a_throw_fails_it() {
        let dir = module_dir(
            "refused",
            &[("a.js", "import { state } from 'longshot/game';\n"), ("b.js", "throw new Error('no');\n")],
        );
        let s = services();
        let id = ModId::new("me/refused");
        let mut run = ContentModules::over(crate::bind::tables::tables());
        let a = run.run(&s, &ContentModule { id: &id, root: &dir, module: "a.js", system: false });
        assert!(a.unwrap_err().contains("in the content module"));
        let b = run.run(&s, &ContentModule { id: &id, root: &dir, module: "b.js", system: false });
        assert!(b.unwrap_err().starts_with("Error: no"));
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// A stage's reader that has one row, `Enemy_Octorok`'s, and counts the reads it is asked.
    struct OneRow(std::cell::Cell<usize>);

    impl api::services::host::StageReader for OneRow {
        fn read(&self, job: &api::services::host::ReadJob) -> Result<Option<String>, (api::error::ErrorClass, String)> {
            self.0.set(self.0.get() + 1);
            match job {
                api::services::host::ReadJob::Row { key, .. } if key == "Enemy_Octorok" => {
                    Ok(Some("{\"Size\": 3}".into()))
                }
                _ => Ok(None),
            }
        }
    }

    /// `read.rowSync` answers at the call through the stage's reader, with `content.read`; without it, the read is
    /// refused before the reader is asked.
    #[test]
    fn a_content_module_reads_at_the_call_with_content_read() {
        let dir = module_dir(
            "sync",
            &[(
                "c.js",
                "import { item, read } from 'longshot/content';\n\
                 const row = read.rowSync('ActorInfo', 'Enemy_Octorok');\n\
                 if (row.Size !== 3 || read.rowSync('ActorInfo', 'Enemy_None') !== null) throw new Error('read');\n\
                 item({ id: 'boots', from: 'Item_Boots_Iron' });\n",
            )],
        );
        for (perms, ok) in [(&["content.add", "content.read"][..], true), (&["content.add"][..], false)] {
            let mut s = services();
            let id = ModId::new("me/sync");
            granted(&mut s, &id, perms);
            s.content_begin(&id, "", false);
            let reader = std::rc::Rc::new(OneRow(std::cell::Cell::new(0)));
            s.content_reads(Some(std::rc::Rc::clone(&reader) as std::rc::Rc<dyn api::services::host::StageReader>));
            let r = ContentModules::new(crate::NATIVES)
                .run(&s, &ContentModule { id: &id, root: &dir, module: "c.js", system: false });
            if ok {
                assert_eq!(r, Ok(()));
                assert_eq!(reader.0.get(), 2, "each read asked the stage's reader at the call");
                assert_eq!(s.content_end().expect("declared").len(), 1);
            } else {
                assert!(r.unwrap_err().contains("content.read"), "refused for the permission");
                assert_eq!(reader.0.get(), 0, "the reader is not asked");
            }
        }
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// A stage's reader whose every answer is one large array: 5000 placements-like values, some 400 KiB as JSON.
    struct Large;

    impl api::services::host::StageReader for Large {
        fn read(&self, _: &api::services::host::ReadJob) -> Result<Option<String>, (api::error::ErrorClass, String)> {
            let one = "{\"id\":\"00000000000000ff\",\"actor\":\"Obj_Pot_A_01\",\"position\":[1.5,2.5,3.5],\"params\":{\"k\":1}}";
            Ok(Some(format!("[{}]", vec![one; 5000].join(","))))
        }
    }

    /// A sync read's answer past what a value made from text holds (256 KiB) reaches the module whole, as the async
    /// forms' answers do: a whole map's placements are some 900 KiB (Kokiri Forest's). Its objects keep their keys in
    /// the order the game wrote them, as the async forms' do (a map page read both ways is the same text).
    #[test]
    fn a_sync_read_answers_past_a_values_size() {
        let dir = module_dir(
            "large",
            &[(
                "c.js",
                "import { item, read } from 'longshot/content';\n\
                 const all = read.placementsSync('KokiriForest_Child');\n\
                 if (all.length !== 5000 || all[4999].position[2] !== 3.5) throw new Error('read ' + all.length);\n\
                 const keys = Object.keys(all[0]).join();\n\
                 if (keys !== 'id,actor,position,params') throw new Error('keys ' + keys);\n\
                 item({ id: 'boots', from: 'Item_Boots_Iron' });\n",
            )],
        );
        let mut s = services();
        let id = ModId::new("me/large");
        granted(&mut s, &id, &["content.add", "content.read"]);
        s.content_begin(&id, "", false);
        s.content_reads(Some(std::rc::Rc::new(Large) as std::rc::Rc<dyn api::services::host::StageReader>));
        let r = ContentModules::new(crate::NATIVES)
            .run(&s, &ContentModule { id: &id, root: &dir, module: "c.js", system: false });
        assert_eq!(r, Ok(()));
        assert_eq!(s.content_end().expect("declared").len(), 1);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_declaration_without_its_permission_is_refused() {
        let dir = module_dir(
            "perm",
            &[(
                "c.js",
                "import { item } from 'longshot/content';\n\
                 item({ id: 'boots', from: 'Item_Boots_Iron' });\n",
            )],
        );
        let s = services();
        let id = ModId::new("me/perm");
        s.content_begin(&id, "", false);
        let r = ContentModules::new(crate::NATIVES)
            .run(&s, &ContentModule { id: &id, root: &dir, module: "c.js", system: false });
        assert!(r.unwrap_err().contains("content.add"));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
