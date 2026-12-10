// The results window: the newest kept result (run.ts keep), as the CLI prints it: what it ran on, then a row each area
// and the whole run.

import benchmark from "longshot/benchmark";
import log from "longshot/log";
import { Box, Text, Window, mount, styles } from "longshot/ui";
import type { Mounted } from "longshot/ui";
import { Button, Column, Row, Section } from "longshot/ui/kit";
import { BENCHMARK_VERSION } from "./script.ts";

/** One row's numbers, as the results hold them. */
interface Numbers {
  readonly name?: string;
  readonly frames?: number;
  readonly seconds?: number;
  readonly fps?: number;
  readonly low1?: number;
  readonly low01?: number;
  readonly p99Ms?: number;
  readonly maxMs?: number;
  readonly hitches?: number;
  readonly idle?: { readonly fps?: number };
  readonly moving?: { readonly fps?: number };
}

const s = styles({
  head: { color: "$muted", fontWeight: "bold" },
  // (the labels' column a fixed width, never squeezed by a long value; a long value wraps in its own column)
  label: { color: "$muted", size: { width: 200 }, flexShrink: 0 },
  value: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  name: { size: { width: 330 } },
  cell: { size: { width: 115 }, textAlign: "end" },
  total: { fontWeight: "bold" },
  // (the table's explanation from the table's own left edge, not the kit Note's rows' inset)
  explain: { color: "$muted", fontSize: "$text.small" },
  buttons: { margin: { top: "$space.3" } },
  // (the window itself filled, edge to edge under its title bar: a window draws no fill of its own, and a box inside
  //  it would leave the window's inset around it see-through)
  window: { background: "$surface", padding: "$space.4" },
  // (the window's width, so the Results by area row runs across it)
  full: { size: { width: "100%" } },
  badge: {
    padding: { left: 28, right: 28, top: 12, bottom: 12 }, borderRadius: 12,
    background: "#101010e0",
  },
  badgeText: { fontSize: 40, fontWeight: "bold", color: "#ffffff", textWrapMode: "noWrap" },
});

/** The badge's text: "Benchmark v0.1", and a preset's name after it ("Benchmark v0.1: 1080p"). */
export function badgeText(preset: string | null): string {
  return `Benchmark v${BENCHMARK_VERSION}${preset ? `: ${preset}` : ""}`;
}

/** The badge in the top left corner for the whole run, over the hearts: the screen is the benchmark's, not a game's. */
export function showBadge(preset: string | null): Mounted {
  return mount(
    <Box style={s.badge}><Text style={s.badgeText} maxLines={1}>{badgeText(preset)}</Text></Box>,
    { surface: "hud", id: "badge", title: "Benchmark", region: "top-left", margin: 32, hideWithGame: false },
  );
}

const COLUMNS = ["Avg FPS", "1% low", "0.1% low", "p99 ms", "Max ms", "Hitches", "Still FPS", "Moving FPS"] as const;

/** A number as the table shows it: a tenth, `-` for none. */
export function shown(v: unknown, whole = false): string {
  return typeof v === "number" && Number.isFinite(v) ? (whole ? String(Math.round(v)) : v.toFixed(1)) : "-";
}

/** A still or moving frame rate: `-` where the area had none of those frames (a route has no still part). */
export function rate(v: unknown): string {
  return typeof v === "number" && v > 0 ? shown(v) : "-";
}

/** What the result ran on: a [label, value] line each, a line with nothing to say left out. */
export function details(r: Record<string, unknown>): [string, string][] {
  const changed = Array.isArray(r.changed) ? r.changed.filter((c): c is string => typeof c === "string") : [];
  const text = (k: string) => (typeof r[k] === "string" && r[k] !== "" ? (r[k] as string) : null);
  const gpu = text("gpu") && (text("driver") ? `${text("gpu")} (driver ${text("driver")})` : text("gpu"));
  const fg = text("frameGeneration");
  const drawn = [text("render"), text("upscale"), fg && `frame generation: ${fg}`].filter((p) => p).join(", ");
  const total = (r.total ?? {}) as Numbers;
  const passes = `${shown(r.passes, true)} pass${r.passes === 1 ? "" : "es"}`;
  const lines: [string, string | null][] = [
    ["Benchmark", text("benchmark") && `v${text("benchmark")}`],
    // (the version, and the system it ran on after it: "v4.1.0 (Linux)")
    ["Longshot", text("version") && `${text("version")!.replace(/^Longshot /, "")}${text("os") ? ` (${text("os")})` : ""}`],
    ["GPU", gpu],
    ["CPU", text("cpu")],
    // (what was asked, on one line: a preset's name alone says it all (its size, no upscaler, uncapped, V-Sync off); your
    //  own, its size and upscaler, then every run's)
    // (a preset changed by a launch option or a setting of the player's says what changed it)
    ["Settings", (text("preset") ? [`preset ${text("preset")}`, changed.length ? `changed: ${changed.join(", ")}` : ""] : ["your own", drawn, "uncapped, V-Sync off", changed.length ? `changed: ${changed.join(", ")}` : ""]).filter((p) => p).join(", ")],
    ["Measured", `${passes}, ${shown(total.frames, true)} frames over ${shown(total.seconds, true)} s`],
  ];
  return lines.filter((l): l is [string, string] => !!l[1]);
}

/** The result as text, the way `longshot-builder play --benchmark` prints it: the window's Copy. */
export function asText(r: Record<string, unknown>): string {
  const areas = Array.isArray(r.areas) ? (r.areas as Numbers[]) : [];
  const rows: [string, Numbers][] = [...areas.map((a): [string, Numbers] => [a.name ?? "-", a]), ["All", (r.total ?? {}) as Numbers]];
  const width = Math.max(26, ...rows.map(([n]) => n.length));
  const cells = (name: string, v: string[]) =>
    name.padEnd(width) + v.map((c, i) => "  " + c.padStart(Math.max(6, COLUMNS[i].length))).join("");
  const lines = [
    "Longshot benchmark results",
    ...details(r).map(([label, value]) => `  ${label.padEnd(10)} ${value}`),
    "",
    cells("Area", [...COLUMNS]),
    ...rows.map(([name, n]) =>
      cells(name, [
        ...[n.fps, n.low1, n.low01, n.p99Ms, n.maxMs].map((v) => shown(v)),
        shown(n.hitches, true),
        rate(n.idle?.fps),
        rate(n.moving?.fps),
      ])
    ),
  ];
  return lines.join("\n") + "\n";
}

function Line({ n, total }: { n: Numbers; total?: boolean }) {
  const st = total ? s.total : undefined;
  return (
    <Row>
      <Text style={[s.name, st]}>{total ? "All" : n.name ?? "-"}</Text>
      {[n.fps, n.low1, n.low01, n.p99Ms, n.maxMs].map((v) => <Text style={[s.cell, st]}>{shown(v)}</Text>)}
      <Text style={[s.cell, st]}>{shown(n.hitches, true)}</Text>
      <Text style={[s.cell, st]}>{rate(n.idle?.fps)}</Text>
      <Text style={[s.cell, st]}>{rate(n.moving?.fps)}</Text>
    </Row>
  );
}

/** The small window saying why the last run the menu asked for stopped, open and focused (the results window's look). */
export function showStopped(why: string): Mounted {
  const w: Mounted = mount(
    <Window title="Benchmark stopped" width={640} popOut={false} style={s.window}>
      <Box style={s.full}>
        <Column gap="$space.2" style={s.full}>
          <Text>The benchmark stopped before its end, so it has no result:</Text>
          <Text>{why}</Text>
          <Box style={s.buttons}>
            <Row justify="end" gap="$space.2">
              <Button onPress={() => {
                if (!benchmark.openLogs()) log.info("benchmark: the logs folder opens only in a game Longshot Builder started");
              }}>Open logs</Button>
              <Button onPress={() => w.close()}>Close</Button>
            </Row>
          </Box>
        </Column>
      </Box>
    </Window>,
    { open: true, focus: true },
  );
  return w;
}

/** The window of `r` (one kept result), open and focused. */
export function showResults(r: Record<string, unknown>): Mounted {
  const areas = Array.isArray(r.areas) ? (r.areas as Numbers[]) : [];
  const total = (r.total ?? {}) as Numbers;
  const when = typeof r.at === "number" ? new Date(r.at).toLocaleString() : null;
  // (the whole run's average and 1% low under Ran: the table by area is shut at first)
  const overall: [string, string] = ["Result", `${shown(total.fps)} FPS average, ${shown(total.low1)} FPS 1% low`];
  const lines = [...details(r), ...(when ? [["Ran", when] as [string, string]] : []), overall];
  const w: Mounted = mount(
    <Window title="Results" width={1340} popOut={false} style={s.window}>
      <Box style={s.full}>
        <Column gap="$space.2" style={s.full}>
          {lines.map(([label, value]) => (
            <Row>
              <Text style={s.label}>{label}</Text>
              <Text style={s.value}>{value}</Text>
            </Row>
          ))}
          {/* (the table shut at first: the Result line above says the whole run's) */}
          <Section id="benchmark:results" title="Results by area" shut>
            <Column gap="$space.2">
              <Row>
                <Text style={[s.name, s.head]}>Area</Text>
                {COLUMNS.map((c) => <Text style={[s.cell, s.head]}>{c}</Text>)}
              </Row>
              {areas.map((a) => <Line n={a} />)}
              <Line n={total} total />
              <Text style={s.explain}>
                The 1% and 0.1% lows are the frame rates of the slowest 1% and 0.1% of frames. A hitch is a frame over 50
                ms and over three times the usual frame. Still and Moving are the frame rates while Link stands and runs.
              </Text>
            </Column>
          </Section>
          <Box style={s.buttons}>
            <Row justify="end" gap="$space.2">
              <Button onPress={() => {
                if (!benchmark.copy(asText(r))) log.info("benchmark: the results could not be copied");
              }}>Copy</Button>
              <Button onPress={() => {
                if (!benchmark.openLogs()) log.info("benchmark: the logs folder opens only in a game Longshot Builder started");
              }}>Open logs</Button>
              <Button onPress={() => w.close()}>Close</Button>
            </Row>
          </Box>
        </Column>
      </Box>
    </Window>,
    { open: true, focus: true },
  );
  return w;
}
