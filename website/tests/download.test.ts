// The download links (src/lib/launcher-releases.ts, src/lib/download-route.ts): the channel rules, the same cases as the
// launcher's scripts/release.py tests (tests/test_release.py, Channels), and what each /download/ path answers. No network.
import assert from "node:assert/strict";
import test from "node:test";
import { assetOf, best, newest, versionKey, launcherVersions, parseDownloadPath, resolve, fetchReleases, fetchVersions, checkedHashes, derToRaw, signedBy, parseSums, RELEASE_KEYS } from "../src/lib/launcher-releases.ts";
import { answerDownload, answerVersions } from "../src/lib/download-route.ts";
import { readFileSync } from "node:fs";
import { validateLauncherVersions } from "../src/lib/launcher-view.ts";

const OLD = ["windows-x64-setup.exe", "windows-x64-portable.zip", "x86_64.AppImage"];
const V2 = ["windows-x64.exe", "windows-x64.zip", "linux-x64.AppImage", ...OLD];
const rel = (tag_name, draft, prerelease, files = OLD) => ({
  tag_name, draft, prerelease, html_url: `https://git.magicbean.dev/MagicBeanDev/LongshotLauncher/releases/tag/${tag_name}`,
  assets: [...files.map((f) => ({ name: `LongshotLauncher-${tag_name}-${f}`, browser_download_url: `https://f/${tag_name}/${f}` })),
           { name: "SHA256SUMS", browser_download_url: "https://f/SHA256SUMS" }, { name: "SHA256SUMS.sig", browser_download_url: "https://f/SHA256SUMS.sig" }],
});
const ctx = { waitUntil() {} };

test("the version order", () => {
  const order = ["v1.0.0", "v1.0.1", "v1.0.10", "v1.1.0", "v10.0.0"];
  const cmp = (a, b) => { const x = versionKey(a), y = versionKey(b); for (let i = 0; i < 3; i++) if (x[i] !== y[i]) return x[i] - y[i]; return 0; };
  assert.deepEqual([...order].reverse().sort(cmp), order);
  assert.equal(versionKey("nightly-1-aaaaaaaa"), null);
  assert.equal(versionKey("v1.1.0-rc.1"), null);   // (an old release candidate: no version)
});

test("what each channel offers", () => {
  const rels = [rel("v1.0.0", false, false), rel("v1.1.0-rc.1", false, true), rel("v1.1.0-rc.2", true, true), rel("v1.2.0", true, false),
                rel("nightly-9-aaaaaaaa", false, true), rel("nightly-12-bbbbbbbb", false, true), rel("nightly-100-cccccccc", true, true),
                rel("tools", false, true), rel("v0.9.0", false, false)];
  assert.equal(newest(rels, "stable").tag_name, "v1.0.0");                 // (drafts never)
  assert.equal(newest(rels, "nightly").tag_name, "nightly-12-bbbbbbbb");   // (by count, not by text)
  rels.push(rel("v1.1.0", false, false));
  assert.equal(newest(rels, "stable").tag_name, "v1.1.0");                 // (the old v1.1.0-rc.N on no channel)
  rels.push(rel("v1.2.0", false, true));                                   // (a vX.Y.Z marked pre-release is no stable)
  assert.equal(newest(rels, "stable").tag_name, "v1.1.0");
});

test("the best channel: stable, else nightly", () => {
  const rels = [rel("nightly-10-968b7963", false, true)];
  assert.deepEqual(best(rels).map((x) => x && (x.tag_name || x)), ["nightly", "nightly-10-968b7963"]);
  rels.push(rel("v1.0.0-rc.1", false, true));
  assert.equal(best(rels)[0], "nightly");   // (an old release candidate is on no channel)
  rels.push(rel("v1.0.0", false, false));
  assert.equal(best(rels)[0], "stable");
  assert.deepEqual(best([]), [null, null]);
});

test("each file by its kind: the current name first, else the old one", () => {
  const old = rel("v1.0.0", false, false, ["windows-x64-setup.exe", "x86_64.AppImage"]);
  assert.equal(assetOf(old, "windows").name, "LongshotLauncher-v1.0.0-windows-x64-setup.exe");
  assert.equal(assetOf(old, "linux").name, "LongshotLauncher-v1.0.0-x86_64.AppImage");
  assert.equal(assetOf(old, "windows-portable"), null);
  const v2 = rel("v2.0.0", false, false, V2);
  assert.equal(assetOf(v2, "windows").name, "LongshotLauncher-v2.0.0-windows-x64.exe");
  assert.equal(assetOf(v2, "linux").name, "LongshotLauncher-v2.0.0-linux-x64.AppImage");
  // (Longshot's builder is never a launcher file)
  assert.equal(assetOf({ assets: [{ name: "Longshot-v3.0.0-x86_64.AppImage" }] }, "linux"), null);
});

test("a release with portable mode built in offers no portable file, and its old links get the Windows program", () => {
  const release = rel("nightly-12-aaaaaaaa", false, true, V2);
  assert.equal(launcherVersions([release]).channels.nightly.downloads["windows-portable"], undefined);
  for (const path of ["launcher/windows-portable", "launcher/nightly/windows-portable"]) {
    assert(resolve(parseDownloadPath(path.split("/")), [release]).redirect.endsWith("/windows-x64.exe"), path);
  }
  // (before v2: the zip)
  assert(resolve(parseDownloadPath(["launcher", "windows-portable"]), [rel("v1.0.0", false, false)]).redirect.endsWith("portable.zip"));
});

test("the versions use the redirect channel rules and only that release's files", () => {
  const releases = [rel("v1.0.0", false, false, ["windows-x64-setup.exe"]),
    rel("v1.1.0-rc.2", false, true), rel("v9.0.0", true, false), rel("nightly-12-aaaaaaaa", false, true)];
  const result = launcherVersions(releases);
  assert.equal(result.bestChannel, best(releases)[0]);
  for (const channel of ["stable", "nightly"]) {
    assert.equal(result.channels[channel].tag, newest(releases, channel).tag_name);
    assert.equal(result.channels[channel].downloads.windows, assetOf(newest(releases, channel), "windows").browser_download_url);
    assert.equal(result.channels[channel].game, undefined);   // (no game list given)
  }
  assert.equal(result.channels.stable.downloads.linux, undefined);
  assert.deepEqual(launcherVersions([]), { bestChannel: null, channels: { stable: null, nightly: null } });
  // (with the game's releases: the Longshot version each channel builds)
  const games = [rel("v3.2.0", false, false, []), rel("nightly-90-bbbbbbbb", false, true, [])];
  assert.equal(launcherVersions(releases, games).channels.stable.game, "v3.2.0");
  assert.equal(launcherVersions(releases, games).channels.nightly.game, "nightly-90-bbbbbbbb");
  assert.equal(launcherVersions(releases, []).channels.stable.game, null);
});

test("the versions carry each file's size from the same release", () => {
  const release = rel("v1.0.0", false, false);
  release.assets[0].size = 40 * 1048576;
  const metadata = launcherVersions([release]);
  assert.equal(metadata.channels.stable.sizes.windows, 40 * 1048576);
  assert.equal(metadata.channels.stable.sizes.linux, undefined);   // (no size given)
  assert.equal(metadata.channels.stable.url, release.html_url);
});

/** fetch answering from routes ({ url start: Response or a function }), every request logged */
function withFetch(t, routes) {
  const asked = [];
  const previous = [Object.getOwnPropertyDescriptor(globalThis, "caches"), globalThis.fetch];
  Object.defineProperty(globalThis, "caches", { configurable: true, value: undefined });
  globalThis.fetch = async (url) => {
    asked.push(String(url));
    for (const [start, answer] of Object.entries(routes)) if (String(url).startsWith(start)) return typeof answer === "function" ? answer() : answer.clone();
    return new Response("", { status: 404 });
  };
  t.after(() => { if (previous[0]) Object.defineProperty(globalThis, "caches", previous[0]); else delete globalThis.caches; globalThis.fetch = previous[1]; });
  return asked;
}
const LAUNCHER_API = "https://git-cdn.magicbean.dev/api/v1/repos/MagicBeanDev/LongshotLauncher/releases";
const GAME_API = "https://git-cdn.magicbean.dev/api/v1/repos/MagicBeanDev/Longshot/releases";

test("the release list comes from the cache when it has it", async (t) => {
  const release = rel("v1.0.0", false, false);
  const previous = [Object.getOwnPropertyDescriptor(globalThis, "caches"), globalThis.fetch];
  Object.defineProperty(globalThis, "caches", { configurable: true, value: { default: { match: async () => Response.json([release]) } } });
  globalThis.fetch = async () => { throw new Error("the cache answers"); };
  t.after(() => { if (previous[0]) Object.defineProperty(globalThis, "caches", previous[0]); else delete globalThis.caches; globalThis.fetch = previous[1]; });
  assert.equal(launcherVersions(await fetchReleases(ctx)).channels.stable.tag, "v1.0.0");
});

test("the launcher's and the game's lists are asked for at once, through the CDN, and the game's may fail", async (t) => {
  let pending = 0, most = 0;
  const slow = (body) => async () => { pending++; most = Math.max(most, pending); await new Promise((r) => setTimeout(r, 20)); pending--; return Response.json(body); };
  const asked = withFetch(t, { [LAUNCHER_API]: slow([rel("v1.0.0", false, false)]), [GAME_API]: slow([rel("v3.2.0", false, false, [])]) });
  const { versions } = await fetchVersions(ctx);
  assert.equal(most, 2);
  assert.equal(versions.channels.stable.game, "v3.2.0");
  // (the mirror first, which has no list here, then the forge's through the CDN)
  assert(asked.every((url) => url.startsWith("https://git-cdn.magicbean.dev/") || url.startsWith("https://releases.magicbean.dev/")));
  const failing = withFetch(t, { [LAUNCHER_API]: Response.json([rel("v1.0.0", false, false)]), [GAME_API]: new Response("", { status: 500 }) });
  assert.equal((await fetchVersions(ctx)).versions.channels.stable.game, undefined);
  assert.equal(failing.filter((url) => url.startsWith("https://git-cdn.")).length, 2);
});

test("the release mirror's list is read first, and the forge is not asked", async (t) => {
  const mirror = "https://releases.magicbean.dev/MagicBeanDev/LongshotLauncher/releases.json";
  const base = "https://releases.magicbean.dev/MagicBeanDev/LongshotLauncher/releases/download/v1.0.0/";
  const listed = rel("v1.0.0", false, false);
  listed.assets = listed.assets.map((a) => ({ ...a, browser_download_url: base + a.name }));
  const asked = withFetch(t, { [mirror]: Response.json([listed]) });
  const releases = await fetchReleases(ctx);
  assert.deepEqual(asked, [mirror]);
  assert(releases[0].assets.every((a) => a.browser_download_url.startsWith(base)));
  assert.equal(launcherVersions(releases).channels.stable.tag, "v1.0.0");
  // (the install page's channel picker takes the mirror's links)
  const checked = validateLauncherVersions(structuredClone(launcherVersions(releases)));
  assert(Object.values(checked.channels.stable.downloads).every((u) => u.startsWith(base)));
  assert.equal(checked.channels.stable.url, "https://git.magicbean.dev/MagicBeanDev/LongshotLauncher/releases/tag/v1.0.0");
  const empty = withFetch(t, { [mirror]: Response.json([]), [LAUNCHER_API]: Response.json([rel("v1.0.0", false, false)]) });
  assert.equal((await fetchReleases(ctx))[0].tag_name, "v1.0.0");
  assert(empty.some((url) => url.startsWith(LAUNCHER_API)));
});

test("a mirror list that isn't usable is the forge's: malformed entries, or no answer in time", async (t) => {
  const mirror = "https://releases.magicbean.dev/MagicBeanDev/LongshotLauncher/releases.json";
  const asset = (url) => [{ tag_name: "v1.0.0", assets: [{ name: "LongshotLauncher-v1.0.0-x86_64.AppImage", browser_download_url: url }] }];
  for (const bad of [[null], [{ tag_name: "v1.0.0" }], [{ tag_name: "v1.0.0", assets: [{ name: 1 }] }],
                     asset("not a url"), asset("http://releases.magicbean.dev/x"), asset("https://evil.example/x"),
                     asset("https://user@releases.magicbean.dev/x"), asset("https://releases.magicbean.dev:8443/x"),
                     ...["https://releases.magicbean.dev/MagicBeanDev/LongshotLauncher/releases/tag/v1.0.0",
                         "https://git.magicbean.dev/MagicBeanDev/Longshot/releases/tag/v1.0.0", "https://git.magicbean.dev/x"]
                       .map((page) => [{ ...rel("v1.0.0", false, false), html_url: page,
                                         assets: [] }])]) {
    const asked = withFetch(t, { [mirror]: Response.json(bad), [LAUNCHER_API]: Response.json([rel("v1.0.0", false, false)]) });
    assert.equal(launcherVersions(await fetchReleases(ctx)).channels.stable.tag, "v1.0.0", JSON.stringify(bad));
    assert(asked.some((url) => url.startsWith(LAUNCHER_API)));
  }
  // (a mirror that never answers: given up after MIRROR_MS, the forge asked)
  const previous = globalThis.fetch;
  const asked = [];
  // (AbortSignal.timeout's timer doesn't keep Node running: this one does, and fails the test if the abort never comes)
  const watchdog = setTimeout(() => assert.fail("the mirror's request was never given up"), 10000);
  globalThis.fetch = (url, init) => {
    asked.push(String(url));
    if (String(url) === mirror) return new Promise((_, no) => init.signal.addEventListener("abort", () => no(init.signal.reason)));
    return Promise.resolve(Response.json([rel("v1.0.0", false, false)]));
  };
  t.after(() => { clearTimeout(watchdog); globalThis.fetch = previous; });
  const started = Date.now();
  assert.equal((await fetchReleases(ctx))[0].tag_name, "v1.0.0");
  assert(Date.now() - started < 5000);
  assert(asked.some((url) => url.startsWith(LAUNCHER_API)));
});

test("the launcher's and the game's lists both come from the mirror, and git-cdn isn't asked", async (t) => {
  const at = (repo) => `https://releases.magicbean.dev/MagicBeanDev/${repo}/releases.json`;
  const onMirror = (r, repo) => ({ ...r, html_url: `https://git.magicbean.dev/MagicBeanDev/${repo}/releases/tag/${r.tag_name}`, assets: r.assets.map((a) => ({ ...a, browser_download_url:
    `https://releases.magicbean.dev/MagicBeanDev/${repo}/releases/download/${r.tag_name}/${a.name}` })) });
  const asked = withFetch(t, { [at("LongshotLauncher")]: Response.json([onMirror(rel("v1.0.0", false, false), "LongshotLauncher")]),
                               [at("Longshot")]: Response.json([onMirror(rel("v3.2.0", false, false, []), "Longshot")]) });
  const { versions } = await fetchVersions(ctx);
  assert.equal(versions.channels.stable.game, "v3.2.0");
  assert.deepEqual([...asked].sort(), [at("Longshot"), at("LongshotLauncher")]);
});

test("which /download/ paths could be answered, read without the releases", () => {
  assert.deepEqual(parseDownloadPath([]), { install: true });
  assert.deepEqual(parseDownloadPath(["launcher"]), { install: true });
  assert.deepEqual(parseDownloadPath(["launcher", "Linux"]), { channel: null, kind: "linux" });
  assert.deepEqual(parseDownloadPath(["launcher", "nightly"]), { channel: "nightly" });
  assert.deepEqual(parseDownloadPath(["launcher", "rc", "windows"]), { channel: "stable", kind: "windows" });
  for (const parts of [["nope"], ["launcher", "mac"], ["launcher", "stable", "mac"], ["launcher", "stable", "linux", "x"], ["launcher", "beta"]]) {
    assert.equal(parseDownloadPath(parts), null, parts.join("/"));
  }
});

test("where each launcher path goes, or why it can't", () => {
  const releases = [rel("v1.0.0", false, false), rel("nightly-12-aaaaaaaa", false, true)];
  const go = (path, list = releases) => resolve(parseDownloadPath(path.split("/")), list);
  assert.deepEqual(go("launcher/linux"), { redirect: "https://f/v1.0.0/x86_64.AppImage" });
  assert.deepEqual(go("launcher/nightly"), { redirect: releases[1].html_url });
  assert.deepEqual(go("launcher/rc/linux"), { redirect: "https://f/v1.0.0/x86_64.AppImage" });   // (old release pages link rc)
  assert.deepEqual(go("launcher/nightly/linux", [releases[0]]), { notFound: "There is no nightly launcher release yet." });
  assert.deepEqual(go("launcher/windows", []), { notFound: "There is no launcher release yet." });
  assert.deepEqual(go("launcher/stable/linux", [rel("v1.0.0", false, false, ["windows-x64-setup.exe"])]), { notFound: "Launcher v1.0.0 has no Linux download." });
});

test("/download/ answers: redirects kept a minute, the install page without the releases", async (t) => {
  const asked = withFetch(t, { [LAUNCHER_API]: Response.json([rel("v1.0.0", false, false)]) });
  for (const path of ["", "/", "/launcher", "/launcher/"]) {
    const response = await answerDownload(path, ctx);
    assert.equal(response.status, 302, path);
    assert.equal(response.headers.get("Location"), "/install/");
  }
  assert.equal(asked.length, 0);
  const file = await answerDownload("/launcher/windows", ctx);
  assert.equal(file.status, 302);
  assert.equal(file.headers.get("Location"), "https://f/v1.0.0/windows-x64-setup.exe");
  assert.equal(file.headers.get("Cache-Control"), "public, max-age=60");
});

test("a path no release could answer is the not-found page at once, kept nowhere", async (t) => {
  const asked = withFetch(t, {});
  const response = await answerDownload("/foo", ctx);
  assert.equal(response.status, 404);
  assert.equal(response.headers.get("Cache-Control"), "no-store");
  assert.match(response.headers.get("Content-Type"), /^text\/html/);
  const html = await response.text();
  assert.match(html, /<h1>That download link is out of date or mistyped\.<\/h1>/);
  assert.match(html, /href="\/install\/"[\s\S]*href="\/help\/"/);
  assert.match(html, /fetch\('\/download\/launcher\/versions\.json'\)/);   // (the newest version, asked for by the browser)
  assert.equal(asked.length, 0);
});

test("a channel or file that isn't there says so, with the newest launcher", async (t) => {
  withFetch(t, { [LAUNCHER_API]: Response.json([rel("v1.0.0", false, false)]) });
  const response = await answerDownload("/launcher/nightly/linux", ctx);
  assert.equal(response.status, 404);
  assert.equal(response.headers.get("Cache-Control"), "no-store");
  const html = await response.text();
  assert.match(html, /out of date or mistyped[\s\S]*<p>There is no nightly launcher release yet\.<\/p>/);
  assert.match(html, /The newest launcher is Longshot Launcher v1\.0\.0 \(stable\)\./);
  assert.doesNotMatch(html, /<script>/);
});

test("an unreadable release list is a 502 page, kept nowhere; versions.json says so too", async (t) => {
  withFetch(t, { [LAUNCHER_API]: new Response("", { status: 503 }) });
  const response = await answerDownload("/launcher/linux", ctx);
  assert.equal(response.status, 502);
  assert.equal(response.headers.get("Cache-Control"), "no-store");
  assert.match(await response.text(), /Can&#39;t reach git\.magicbean\.dev just now\.[\s\S]*MagicBeanDev\/LongshotLauncher\/releases/);
  const versions = await answerVersions(ctx);
  assert.equal(versions.status, 502);
  assert.equal(versions.headers.get("Cache-Control"), "no-store");
});

test("versions.json is the same for everyone, kept a minute", async (t) => {
  withFetch(t, { [LAUNCHER_API]: Response.json([rel("v1.0.0", false, false)]), [GAME_API]: Response.json([]) });
  const response = await answerVersions(ctx);
  assert.equal(response.status, 200);
  assert.equal(response.headers.get("Cache-Control"), "public, max-age=60");
  assert.equal((await response.json()).channels.stable.tag, "v1.0.0");
});

// ---- each file's SHA-256, shown only from a SHA256SUMS signed by a key the launcher trusts ----

test("the download pages trust the keys the launcher trusts (scripts/release_keys.json)", () => {
  const json = JSON.parse(readFileSync(new URL("../../scripts/release_keys.json", import.meta.url), "utf8"));
  assert.deepEqual(RELEASE_KEYS, json.keys);
  assert(RELEASE_KEYS.length > 0);
});

// raw r‖s (WebCrypto) as DER, as openssl writes it (release.py sign)
const toDer = (raw) => {
  const int = (b) => { let i = 0; while (i < b.length - 1 && b[i] === 0) i++; b = b.subarray(i); if (b[0] & 0x80) b = Uint8Array.of(0, ...b); return [0x02, b.length, ...b]; };
  const body = [...int(raw.subarray(0, 32)), ...int(raw.subarray(32))];
  return Uint8Array.from([0x30, body.length, ...body]);
};
const b64 = (bytes) => btoa(String.fromCharCode(...bytes));

async function signer() {
  const pair = await crypto.subtle.generateKey({ name: "ECDSA", namedCurve: "P-256" }, true, ["sign", "verify"]);
  const spki = b64(new Uint8Array(await crypto.subtle.exportKey("spki", pair.publicKey)));
  const sign = async (data) => b64(toDer(new Uint8Array(await crypto.subtle.sign({ name: "ECDSA", hash: "SHA-256" }, pair.privateKey, data))));
  return { spki, sign };
}

const SUMS = new TextEncoder().encode(`${"a".repeat(64)}  LongshotLauncher-v1.0.0-windows-x64-setup.exe\n${"B".repeat(64)} *LongshotLauncher-v1.0.0-x86_64.AppImage\n`);

test("a signature by a trusted key is taken; another key's, other bytes' or a broken one are not", async () => {
  const ours = await signer(), theirs = await signer();
  const sig = await ours.sign(SUMS);
  assert.equal(await signedBy(SUMS, sig, [ours.spki]), true);
  assert.equal(await signedBy(SUMS, sig, [theirs.spki, ours.spki]), true);   // (any trusted key)
  assert.equal(await signedBy(SUMS, await theirs.sign(SUMS), [ours.spki]), false);
  assert.equal(await signedBy(new TextEncoder().encode("other"), sig, [ours.spki]), false);
  assert.equal(await signedBy(SUMS, "not base64!", [ours.spki]), false);
  assert.equal(await signedBy(SUMS, b64(Uint8Array.of(0x30, 0)), [ours.spki]), false);
  for (let i = 0; i < 20; i++) assert.equal(derToRaw(toDer(crypto.getRandomValues(new Uint8Array(64)))).length, 64);
});

test("SHA256SUMS's lines, text or binary mode", () => {
  assert.deepEqual(parseSums(new TextDecoder().decode(SUMS)), {
    "LongshotLauncher-v1.0.0-windows-x64-setup.exe": "a".repeat(64),
    "LongshotLauncher-v1.0.0-x86_64.AppImage": "b".repeat(64),
  });
});

function withSums(t, sums, sig) {
  const release = { tag_name: "v1.3.1", assets: [
    { name: "SHA256SUMS", browser_download_url: "https://f/SHA256SUMS" }, { name: "SHA256SUMS.sig", browser_download_url: "https://f/SHA256SUMS.sig" }] };
  const previous = [Object.getOwnPropertyDescriptor(globalThis, "caches"), globalThis.fetch];
  Object.defineProperty(globalThis, "caches", { configurable: true, value: { default: { match: async () => undefined, put: async () => {} } } });
  globalThis.fetch = async (url) => (String(url).endsWith(".sig") ? (sig === null ? new Response("", { status: 404 }) : new Response(sig)) : new Response(sums));
  t.after(() => { if (previous[0]) Object.defineProperty(globalThis, "caches", previous[0]); else delete globalThis.caches; globalThis.fetch = previous[1]; });
  return release;
}

test("a release's SHA-256s are given only when its SHA256SUMS is signed by the launcher's key", async (t) => {
  // (the real key's private half is nobody's here: a signature by another key gives nothing, and the page no hash)
  const other = await signer();
  assert.equal(await checkedHashes(withSums(t, SUMS, await other.sign(SUMS)), { waitUntil() {} }), null);
  assert.equal(await checkedHashes(withSums(t, SUMS, null), { waitUntil() {} }), null);
  assert.equal(await checkedHashes({ tag_name: "v1.0.0", assets: [] }, { waitUntil() {} }), null);
});

test("a real release signed by the launcher's key gives each file's SHA-256", async (t) => {
  // (launcher v1.3.1's own SHA256SUMS and SHA256SUMS.sig, as released)
  const sums = readFileSync(new URL("./fixtures/launcher-SHA256SUMS", import.meta.url));
  const sig = readFileSync(new URL("./fixtures/launcher-SHA256SUMS.sig", import.meta.url), "utf8");
  const hashes = await checkedHashes(withSums(t, sums, sig), { waitUntil() {} });
  assert.equal(hashes["LongshotLauncher-v1.3.1-windows-x64-setup.exe"], "6867225951d74eb9a6720df63b3df392e3d3b5f23936d88b831ea38ce80c3dbb");
  assert.equal(hashes["LongshotLauncher-v1.3.1-x86_64.AppImage"], "a4b5d636ef455078e49c167c897ee0710e10dd7ac80b94252e2a376c3921f541");
  // (a byte changed in SHA256SUMS: nothing)
  const bad = new Uint8Array(sums); bad[0] ^= 1;
  assert.equal(await checkedHashes(withSums(t, bad, sig), { waitUntil() {} }), null);
});

test("checked SHA-256s are kept under a key naming the release's repository", async (t) => {
  const keys = [];
  const previous = [Object.getOwnPropertyDescriptor(globalThis, "caches"), globalThis.fetch];
  Object.defineProperty(globalThis, "caches", { configurable: true,
    value: { default: { match: async (key) => { keys.push(key.url); }, put: async (key) => { keys.push(key.url); } } } });
  globalThis.fetch = async () => new Response("", { status: 404 });
  t.after(() => { if (previous[0]) Object.defineProperty(globalThis, "caches", previous[0]); else delete globalThis.caches; globalThis.fetch = previous[1]; });
  const release = rel("v1.0.0", false, false);
  await checkedHashes(release, { waitUntil() {} });
  await checkedHashes(release, { waitUntil() {} }, "MagicBeanDev/Longshot");
  assert(keys.slice(0, 2).every((key) => key.includes("/MagicBeanDev/LongshotLauncher/releases/v1.0.0?")), keys.join());
  assert(keys.slice(2).every((key) => key.includes("/MagicBeanDev/Longshot/releases/v1.0.0?")), keys.join());
});
