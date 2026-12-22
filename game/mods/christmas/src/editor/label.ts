// The line of text beside an editor's target.

// A billboard's text is at most 128 bytes of UTF-8 (past that setText throws, and three in a minute stop the mod)
const LABEL_BYTES = 128;
const utf8 = (t: string) => {
  let n = 0;
  for (let i = 0; i < t.length; i++) {
    const c = t.charCodeAt(i);
    n += c < 0x80 ? 1 : c < 0x800 ? 2 : c >= 0xd800 && c < 0xe000 ? 2 : 3;
  }
  return n;
};

/** The parts joined, the last left off until it fits. */
export function fit(parts: string[]): string {
  const p = [...parts];
  let t = p.join(" · ");
  while (p.length > 1 && utf8(t) > LABEL_BYTES) {
    p.pop();
    t = p.join(" · ");
  }
  while (utf8(t) > LABEL_BYTES) t = t.slice(0, -1);
  return t;
}
