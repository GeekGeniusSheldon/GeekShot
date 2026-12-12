// The pages published from the repository's own documents: the site path, then the file it is made from.
// Only these are published; other notes stay on Forgejo until they are added here.
export const contentPages: Record<string, string> = {
  'install': 'docs/user/getting-started.md',
  'install/steam-deck': 'docs/user/steam-deck-playbook.md',
  'requirements': 'docs/user/requirements.md',
  'settings': 'docs/user/graphics-and-controls.md',
  'settings/advanced': 'docs/user/advanced.md',
  'saves': 'docs/user/updates-and-saves.md',
  'mods': 'docs/user/using-mods.md',
  'mod-packs': 'docs/user/mod-packs.md',
  'help': 'docs/user/common-issues.md',
  'help/report': 'docs/user/reporting-and-contributing.md',
  'help/performance': 'docs/user/performance-report.md',
  'privacy': 'docs/user/privacy.md',
};

// Each page's description: what search engines and shared links show under its title.
export const pageDescriptions: Record<string, string> = {
  'install': 'Install Longshot: check your PC, download the Longshot Launcher, and build the game for Windows or Linux from your own copy.',
  'install/steam-deck': 'Build and play Longshot on the Steam Deck LCD and OLED: install, add it to Steam, play from Game Mode, and what to expect.',
  'requirements': 'The PC you need for Longshot: minimum and recommended graphics, processor, memory and disk, for Windows and Linux.',
  'settings': 'Every setting in Longshot’s menu: what to change first on your PC, graphics, upscaling, display and controls.',
  'settings/advanced': 'Advanced Longshot setup: build options, DLSS, FSR and XeSS, VR headsets, switches, the command line and the sandbox.',
  'saves': 'Update Longshot without losing anything: back up your saves and settings, and import a save from an emulator or Hookshot.',
  'mods': 'Install and use mods in Longshot: HD textures, music, trackers and more; which kinds it plays, staying safe, and making your own.',
  'mod-packs': 'Play with a separate set of mods and saves, review a pack before updating it, or share your own setup with friends.',
  'help': 'Fixes for common Longshot problems: installing and building, starting the game, graphics, performance, controls, saves and antivirus warnings.',
  'help/report': 'Report a bug in Longshot: what to include, where the log is, and how to help the team fix it.',
  'help/performance': 'The game runs slowly or stutters? Have Longshot measure itself and send the team a performance report.',
  'privacy': 'What Longshot, its launcher and the Test Farm send to Team MagicBean, why, who can read it and how to have it removed.',
};

// The other way round, for rewriting a document's links to other published documents. docs/README.md is the docs
// folder's index: a link to it goes to the site's front page.
export const pageForSource = new Map<string, string>([
  ...Object.entries(contentPages).map(([page, source]): [string, string] => [source, page]),
  ['docs/README.md', ''],
]);
