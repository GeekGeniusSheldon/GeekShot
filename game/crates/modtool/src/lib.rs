//! `Longshot.exe mod <command>`: every mod tool, in the builder, on the game's own crates. Node is never needed to
//! make, test, pack or install a mod.
//!
//! The builder parses its own flags (`--profile`, `--output`; the cache is LONGSHOT_CACHE's) and hands the rest to
//! [`run`] with its context ([`BuilderCx`]). Each command is a module of `cmd`; they share:
//!
//! - [`args`]: a command's own arguments;
//! - [`out`]: what it says, lines or one JSON document (`--output json`, for the launcher);
//! - [`files`] and [`hash`]: a mod's shipped files and their content hash, the one hash the store, a repo's
//!   release and a package agree on.
//!
//! One implementation of each part: the manifest is `api`'s, TypeScript is `script`'s (oxc, as the game compiles
//! it), formatting `mod-format`'s, packages and assets `content`'s.

mod anim;
mod apitypes;
pub mod archive;
pub mod args;
pub mod bridge;
mod cmd;
pub mod compat;
mod components;
pub mod cx;
mod declarations;
pub mod download;
pub mod emulators;
pub mod error;
pub mod files;
pub mod gamebanana;
mod gamedata;
mod handle;
pub mod hash;
pub mod import;
mod lint;
pub mod media;
mod moddir;
pub mod modhook;
mod mods_state;
pub mod packs;
mod progress_ops;
pub use mods_state::{LoadingMod, loading_mods, trust_from};
mod native;
pub mod net;
pub mod ops;
pub mod out;
pub mod profile;
mod record;
pub use record::record_mods;
pub mod repo;
mod report;
mod scan;
pub mod service;
pub mod sources;
pub mod testing_game;
pub mod tier;
pub mod unpack;
mod zip;

use std::ffi::OsString;
use std::process::ExitCode;

pub use cx::{BuilderCx, Confirmation, OutputMode, PlayRequest};
pub use error::Error;
use out::Out;

/// `mod help`'s text.
pub const USAGE: &str = "usage: Longshot.exe [--profile DIR] [--output text|json] mod <command> [options]

  Making a mod:
    init [folder] [--id OWNER.NAME] [--test]
                                        a new mod: manifest, src/main.ts, tsconfig.json, the API types;
                                        --test: a starter test too (test/main.test.ts, for mod test)
    types [folder] [--game] [--lib]     the API types (types/longshot.d.ts) refreshed; --game: the types of your
                                        own game's actor components and tree nodes (never commit or ship them);
                                        --lib: a library's mod.d.ts, from its exports
    schema                              mod.toml's JSON Schema, printed (init and types write it to
                                        types/mod.schema.json and name it in mod.toml's #:schema line)
    permissions                         the API's permissions: name, risk, what the player is told, system-only
    check [folder] [--types]            manifest, TypeScript, lint, sites, assets, permissions (--types: tsgo too)
    format [folder] [--check]           the sources formatted with oxc's formatter
    test [folder] [--filter TEXT] [--echo]
                                        the mod's tests, headless, in the game's engine over a fake game
    test [folder] --game [--save NAME] [--window] [--timeout S]
                                        the same tests in the real game's test mode (it plays, tests, quits)
    test [folder] --live [--filter TEXT] [--socket ADDR] [--timeout S]
                                        the same tests now, in the game mod run started
    run [folder] [--eval] [-- game arguments]
                                        play the profile with this mod linked in (dev mode, the control bridge
                                        on), reloaded on change; --eval lets mod eval run code in it (dev: the same)
    vendor [folder] [--condition NAME]  the npm packages it imports copied into vendor/
    pack [folder] [--out FILE]          an .lsmod of the mod
    shaders [folder] [--check]          the screen effects' .glsl compiled to .glsl.spv beside them (--check: only
                                        compare)
    anim <file.gltf> [--out FILE] [--fps 60] [--loop] [--name NAME]
                                        a glTF's animations as an animation file the game reads
    mesh <file.glb> [--out FILE.lsmesh] [--image FILE.png] [--height M | --scale S] [--yaw DEG] [--atlas PX]
                                        a glTF made a static mesh (.lsmesh) and its base colour image, for
                                        content.prop or an actor's mesh
    asset <extract|diff|edit|status|to-patch> [path...] [--mod DIR] [--force]
                                        changed game files as asset patches (romfs/<path>.lspatch), edited in
                                        extracted-assets/ (your game's files: never shipped)
    asset extract <path> --patch FILE.json [--mod DIR]
                                        a preview of the file with typed patches applied, in
                                        extracted-assets/.preview/
    asset files [prefix] | json <path>  the game's paths in the RomFS; a BYML file of the game's as JSON
    skeleton --model <ModelProjectName>.<FmdbName> [--out FILE.skeleton.gltf]
                                        a model's skeleton from your own game, to animate against (never ship it)
    shapes --model <ModelProjectName>.<FmdbName>
                                        a model's shapes and materials from your own game: the parts a mod can
                                        hide (keep the list on this PC)
    sites port [folder] --to IMAGE [--from IMAGE] [--write] [--json]
                                        a mod's own sites (sites.toml) found in another game build, --write
                                        adding each one's builds entry (IMAGE: what a lift made of it)
    data [--out FILE] [--json] [--lists a,b] [--language L]
                                        the game data reference, from your own game (never share it)
    re index [--work DIR | --image DIR] the code index of your own game, on this PC (never share it)
    re fn F | dis F | callers F [--depth N] | callees F [--depth N] | xrefs ADDR | strings TEXT [--regex]
       | const VALUE | vtable ADDR | vslot F
                                        reverse engineering over it, for an unsafe mod's hooks and calls
                                        (mod re help: each one)

  The running game (its control bridge; --socket ADDR, default HOS_CONTROL, else mod run's own):
    where | doctor                      the builder's paths, the bridge, the running game; doctor: as checks
{RUNNING}    allow [id] [--grant PERMISSION]...  a mod of the profile trusted: the builder's window asks the player
    (id: a mod's id, owner/name; default the mod.toml of --mod DIR, else of the folder here)

  Mod sources and the store:
    show <id>[@version]                 a version in the store: its files, source, hash and dates
    serve                               the mod operations as JSON lines on stdin and stdout (for a launcher)
    source add <url> [--path DIR] [--follow-branch] [--accept-key KEY] [--yes]
                                        a source: a git repository (a repo, or one mod), a longshot-repo.json or
                                        an .lsmod (https://); what it is is shown, --yes adds it
    source list [--refresh] | remove <url> | refresh [url] | order <url>...
    tags [--source URL]                 the tags and categories the sources' mods have
    search [words] [--tag T] [--sort relevance|name|updated] [--page N] [--per-page N] [--source URL]
           [--unsafe] [--fits]          --unsafe: unsafe-tier mods too; --fits: only what fits this game
    details <id> [--source URL]         a mod's releases, readme, licences, vendored packages
    installed                           every mod the next start sees (the profile's, the built-in ones): its
                                        manifest, state, trust, warning and build, with its updates and pins
    resolve [--on ID]... [--off ID]...  the load order at the next start, what keeps a mod off, what each needs;
                                        --on/--off: as if those mods were switched so (nothing written)
    build-state                         the code and ExeFS patches the last build put in, and what waits for one
    languages                           the Game language row's choices at the next start: the game's, then the
                                        game languages the mods on add, and the one the profile chose
    settings <id> [--set KEY=VALUE]... [--reset [KEY]...] [--user DIR]
                                        a mod's declared settings and their values; changed as the Mods tab does
    order <id> --up|--down|--to N       a mod moved in the profile's load order (system mods stay first)
    enable <id> | disable <id>          a mod of the profile switched on or off (profile.json, in place)
    pin <id> <version> | unpin <id>     keep a mod at a version (updates leave it), or let it move again
    beta <id> on|off                    get a mod's betas (installs and updates take the newest release that
                                        loads here, beta or not), or only its stable releases (the default)
    install <id> [--version V] [--source URL] [--sha256 HASH] [--plan]
                                        with the dependencies it needs; --plan: only list what it would fetch
    update [id] [--refresh]             one mod, or every mod with an update
    remove <id | mods/folder> [--all-profiles] [--keep-files]
                                        (a mod of your own: its files in mods/ deleted, unless --keep-files)
    add <file.lsmod | file.zip | file.rar | file.7z | folder> [--plan] [--replace [ID]]
                                        a mod of your own, copied into the profile's mods/ (--plan: only say
                                        what it adds; --replace ID: over the profile's mod ID, its grants dropped;
                                        a bare --replace: over any)
    import <folder | file.zip | file.rar | file.7z> [--name NAME] [--plan] [--replace [ID]]...
                                        emulator mods (romfs, exefs, or atmosphere/exefs_patches/<name>;
                                        four folders deep) converted into the profile's mods/, over the
                                        profile's mods of their ids (--name: the one mod's name; --plan: only
                                        say what it adds; --replace ID: over that mod alone, its grants dropped)
    emulators                           the emulators here and their mods for this game (mod import one)
    gamebanana on | off | status        GameBanana's mods offered here (off until turned on, for this PC)
    gamebanana search [words] [--sort default|most_downloaded|most_liked|popular|newest|updated] [--page N]
                                        the game's mods on GameBanana (no words: its browse list)
    gamebanana details <mod>            a GameBanana mod's page: its texts, pictures and files
    gamebanana install <mod> <file> [--mod ID] [--plan] [--replace [ID]]... [--sha256 ID=HASH]...
                                        a file of it downloaded, the mods in it added to the profile's mods/
                                        with where they came from (--mod: only that one of a file of several;
                                        --sha256: the plan's hashes, refused when the file changed since)
    gamebanana updates                  the profile's GameBanana mods with newer files there
    gamebanana adopt <id> <mod> <file>  the profile's mod <id> recorded as from that file of that GameBanana mod,
                                        once the file is found to hold it with the same files
    gc [--dry-run]                      the store's versions no profile uses, removed
    save-progress <slot> [language]     a save slot's Progress lines and what each is in that save (the lines in
                                        full with --output json); refused while the game plays the profile
    save-progress-mark <slot> <line> <revision>
                                        a Progress line marked done in the slot's save, the save copied first;
                                        refused while the game plays the profile, or when the save is no longer
                                        the one save-progress read (its revision)

  folder: the mod's folder, with mod.toml (default: here).";

/// Runs `mod <args>`: the command named first, with the rest. What it says goes to stdout (one JSON document with
/// `--output json`), a failure also to stderr; the exit status is 0, 1 (a failure), 2 (a usage error) or 77 (a tool
/// it needs is not installed).
pub fn run(args: &[OsString], cx: &BuilderCx<'_>) -> ExitCode {
    let mut out = Out::stdout(cx.output);
    let (command, rest) = match args.split_first() {
        Some((c, rest)) => (c.to_string_lossy().into_owned(), rest),
        None => (String::from("help"), &[][..]),
    };
    let outcome = dispatch(&command, rest, cx, &mut out);
    let code = match &outcome {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => e.exit_code(),
    };
    out.finish(&command, &outcome);
    code
}

fn dispatch(command: &str, rest: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> error::Result<()> {
    use cmd::install::Op;
    match command {
        "help" | "--help" | "-h" => {
            out.line(USAGE.replace("{RUNNING}", &cmd::live::usage()));
            Ok(())
        }
        "init" => cmd::init::run(rest, cx, out),
        "types" => cmd::types::run(rest, cx, out),
        "schema" => cmd::schema::run(rest, cx, out),
        "permissions" => cmd::permissions::run(rest, cx, out),
        "check" => cmd::check::run(rest, cx, out),
        "format" => cmd::format::run(rest, cx, out),
        "test" => cmd::test::run(rest, cx, out),
        // (`dev` is `run`'s old name: the game reloads a changed mod itself, and `reload` and `log` talk to it)
        "run" | "dev" => cmd::run::run(rest, cx, out),
        "where" => cmd::doctor::run_where(rest, cx, out),
        "doctor" => cmd::doctor::run_doctor(rest, cx, out),
        "allow" => cmd::allow::run(rest, cx, out),
        "vendor" => cmd::vendor::run(rest, cx, out),
        "modpack" | "fits" | "version-info" => packs::run(command, rest, cx, out),
        "pack" => cmd::pack::run(rest, cx, out),
        "shaders" => cmd::shaders::run(rest, cx, out),
        "anim" => cmd::anim::run(rest, cx, out),
        "mesh" => cmd::mesh::run(rest, cx, out),
        "skeleton" => cmd::skeleton::run(rest, cx, out),
        "shapes" => cmd::shapes::run(rest, cx, out),
        "sites" => cmd::sites::run(rest, cx, out),
        "data" => cmd::data::run(rest, cx, out),
        "re" => cmd::re::run(rest, cx, out),
        "asset" => cmd::asset::run(rest, cx, out),
        "serve" => cmd::serve::run(rest, cx, out),
        "source" => cmd::source::run(rest, cx, out),
        "gamebanana" => cmd::gamebanana::run(rest, cx, out),
        "show" => cmd::show::run(rest, cx, out),
        "install" => cmd::install::run(Op::Install, rest, cx, out),
        "update" => cmd::install::run(Op::Update, rest, cx, out),
        "remove" => cmd::install::run(Op::Remove, rest, cx, out),
        "search" => cmd::install::run(Op::Search, rest, cx, out),
        "details" => cmd::install::run(Op::Details, rest, cx, out),
        "installed" => cmd::install::run(Op::Installed, rest, cx, out),
        "resolve" => cmd::state::resolve_cmd(rest, cx, out),
        "build-state" => {
            crate::args::Args::parse("build-state", rest, &[], &[])?.at_most("build-state", 0)?;
            cmd::state::build_state(cx, out)
        }
        "settings" => cmd::state::settings(rest, cx, out),
        "languages" => {
            crate::args::Args::parse("languages", rest, &[], &[])?.at_most("languages", 0)?;
            cmd::state::languages(cx, out)
        }
        "pin" => cmd::install::run(Op::Pin, rest, cx, out),
        "tags" => cmd::install::run(Op::Tags, rest, cx, out),
        "enable" => cmd::install::run(Op::Enable, rest, cx, out),
        "order" => cmd::install::run(Op::Order, rest, cx, out),
        "disable" => cmd::install::run(Op::Disable, rest, cx, out),
        "unpin" => cmd::install::run(Op::Unpin, rest, cx, out),
        "beta" => cmd::install::run(Op::Beta, rest, cx, out),
        "add" => cmd::install::run(Op::Add, rest, cx, out),
        "import" => cmd::install::run(Op::Import, rest, cx, out),
        "emulators" => {
            let a = crate::args::Args::parse("emulators", rest, &[], &[])?;
            a.at_most("emulators", 0)?;
            let getenv = |k: &str| std::env::var(k).ok();
            let mods = crate::profile::dir_of(cx).ok().map(|d| d.join("mods"));
            let r = emulators::scan(&emulators::Places::here(&getenv), mods.as_deref());
            for m in r["mods"].as_array().into_iter().flatten() {
                out.line(format!(
                    "{}: {} ({})",
                    m["emulator"].as_str().unwrap_or(""),
                    m["name"].as_str().unwrap_or(""),
                    m["folder"].as_str().unwrap_or("")
                ));
            }
            out.result(r);
            Ok(())
        }
        "gc" => cmd::install::run(Op::Gc, rest, cx, out),
        "save-progress" => cmd::install::run(Op::SaveProgress, rest, cx, out),
        "save-progress-mark" => cmd::install::run(Op::SaveProgressMark, rest, cx, out),
        other => match cmd::live::named(other) {
            Some(c) => cmd::live::run(c, rest, cx, out),
            None => Err(Error::Usage(format!("no command {other} (mod help lists them)"))),
        },
    }
}

#[cfg(test)]
pub(crate) mod testing;
