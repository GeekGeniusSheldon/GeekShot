// Neutral public wording for imported menu help and repository activity. Source records, links and runtime
// identifiers remain intact; this changes only descriptive text published by the website.

// (a word in any case, without the i flag: the character's name below must stay case-sensitive, so "link" the web
// word is never caught)
const anyCase = (word: string) => word.replace(/[a-z]/gi, c => `[${c.toUpperCase()}${c.toLowerCase()}]`);
const NAMES = ['Nintendo', 'Zelda', 'Ocarina', 'OoT', 'Hyrule', 'Kokiri', 'Kakariko', 'Deku', 'Goron', 'Zora', 'Ganon',
  'Ganondorf', 'Epona', 'Triforce', 'Navi'];
/** The player character's name where it can only be the character: "Link's", "adult Link", "makes Link run", "Link
 *  walks". Case-sensitive, and never "Link" alone: a capitalised word that starts a sentence, or a product name
 *  ("Quest Link"), stays. */
const LINK_CHARACTER = String.raw`\b(?:[Aa]dult|[Yy]oung|[Cc]hild) Link\b|\bLink['’]s\b|` +
  String.raw`(?<=\b(?:makes|while|behind|from|follows|puts|takes|waking|protects|lets) )Link\b|` +
  String.raw`\bLink(?= (?:walks?|runs?|rolls?|holds?|stands?|swims?|rides?|flies|jumps?|is|was|has|and the camera|back|between)\b)`;
// (every name of the game that imported text is reworded without: publicGameText)
const ANY_GAME_BRANDING = new RegExp(String.raw`\b(?:${NAMES.map(anyCase).join('|')})\b|\b${anyCase('Switch')} 2\b|` +
  String.raw`\b${anyCase('Joy')}-${anyCase('Con')}[Ss]?\b|\bGreat Fair(?:y|ies)\b|${LINK_CHARACTER}`, 'g');
/** The names the site's own pages must not show: the game's title, its maker and the consoles. Areas, items and
 *  characters may be named (the maintainers' choice). scripts/check-site.ts rejects a build that still has one. */
export const GAME_BRANDING = new RegExp(String.raw`\b(?:${['Nintendo', 'Zelda', 'OoT'].map(anyCase).join('|')})\b|` +
  String.raw`\b${anyCase('Ocarina')} ${anyCase('of')} ${anyCase('Time')}\b|\b${anyCase('Switch')} 2\b|` +
  String.raw`\b${anyCase('Joy')}-${anyCase('Con')}[Ss]?\b`);

export function publicGameText(text: string): string {
  return text
    .replace(/\b(?:The\s+)?Legend of Zelda\s*:\s*Ocarina of Time\b/gi, 'the supported game')
    .replace(/\b(?:The\s+)?Legend of Zelda\b|\bOcarina of Time\b|\bZelda\b|\bOoT\b/gi, 'the game')
    .replace(/\bNintendo Switch(?: 2)?\b|\bSwitch 2\b/gi, 'the supported console')
    .replace(/\bSwitch Pro controllers?\b/gi, 'supported motion controllers')
    .replace(/\bSwitch mode\b/gi, 'compatible controller mode')
    .replace(/\bthe Switch\b/g, 'the console')
    .replace(/\bSwitch(?=,)/g, 'Original console')
    .replace(/\bNintendo \(Def\)/g, 'Default (A on right)')
    .replace(/\bNintendo\b/gi, 'original-console')
    .replace(/\bJoy-Cons?\b/gi, 'detachable controllers')
    .replace(/\bKokiri Forest\b/gi, 'the starting forest')
    .replace(/\bKokiri\b/gi, 'starting-area')
    .replace(/\b(?:the )?(?:Great )?Deku Tree\b/gi, 'the first dungeon')
    .replace(/\bDeku Sticks?\b/gi, 'wooden stick')
    .replace(/\bHyrule Field\b/gi, 'the main outdoor area')
    .replace(/\bHyrule Castle\b/gi, 'the castle')
    .replace(/\bHyrule\b/gi, 'the game world') // Some archived runs use only the world name.
    .replace(/\bKakariko(?: Village)?\b/gi, 'the village')
    .replace(/\bGoron City\b/gi, 'the mountain settlement')
    .replace(/\bZora(?:['’]?s)? (?:Rivers?|Domain|Fountain)\b/gi, 'the water region')
    .replace(/\bZoras?\b/gi, 'water-folk')
    .replace(/\bGorons?\b/gi, 'mountain-folk')
    .replace(/\bGanon(?:dorf)?['’]s Castle\b/gi, 'the final castle')
    .replace(/\bGanon(?:dorf)?\b/gi, 'the villain')
    .replace(/\bNavi waking Link\b/g, 'the opening wake-up scene')
    .replace(/\bNavi\b/g, 'the companion')
    .replace(/\b(?:adult|young) Link\b/gi, 'the player character')
    .replace(/\bLink['’]s\b/g, 'the player character’s')
    .replace(new RegExp(LINK_CHARACTER, 'g'), 'the player character')
    .replace(/\bGreat Fairy(?:['’]s)? Fountains?\b/g, 'fairy fountain')
    .replace(/\bGreat Fair(y|ies)\b/g, (_, end) => `fair${end}`)
    .replace(/\bEpona\b/g, 'the horse')
    .replace(/\bTriforce\b/gi, 'the quest relic')
    .replace(/\bocarina\b/gi, 'instrument')
    .replace(/\bDeku\b/gi, 'forest')
    // Players' issue titles name places and characters the list above doesn't know: whatever is left goes, so
    // a new title can't hold back every deployment.
    .replace(ANY_GAME_BRANDING, 'in-game');
}
