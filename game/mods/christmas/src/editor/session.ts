// An editor's run: on or off, whose the view is, and the target in the middle of it. The event's two editors, the lights
// helper (src/lights/helper.ts) and Build mode (src/props/builder.ts), take the same view, clicks and controller, so
// starting one stops the other. While the game holds the world (its pause menu, a cutscene) an editor that is on gives
// the view and the controller back, and takes them again when play goes on.
import game from "longshot/game";
import log from "longshot/log";
import type { Action, Vec3 } from "longshot";
import type { Aim } from "./aim.ts";
import { flyStart, flyStep, flyStop, type Editor } from "./fly.ts";
import { say } from "./input.ts";

type Parts = {
  enabled(): boolean;              // the player allows this editor
  taken(): void;                   // the view is its own: at the start, and after each hold
  draw(at: Vec3 | null): void;     // each frame; null: nothing aimed at, its shapes hidden
  clear(): void;                   // its shapes let go (draw makes them again)
  ended(): void;                   // off: what it had going is dropped
  before?(): void;                 // each frame, before the target is read
  changed?(): void;                // `on` or `wanted` is another
};

const FAULTS = 30;   // frames in a row that fail before the editor gives up
const sessions: Session[] = [];
let paused = false;
const playing = () => { const g = game.state(); return !paused && !g.loading && g.mode === "play"; };

// (told before the menu's first frame, so that the menu has the controller from the start)
game.paused.on((p) => {
  paused = p.paused;
  if (paused) for (const s of sessions) s.hold();
});

export class Session {
  on = false;
  wanted = false;              // asked for while the game holds the world: it starts when play goes on
  map: string | null = null;   // null over a load and while the event is off
  at: Vec3 | null = null;      // the target, null while there is none
  private held = false;        // the game has the view for now
  private faults = 0;
  private presses: (() => void)[] = [];

  constructor(readonly who: Editor, readonly name: string, readonly aim: Aim, private readonly parts: Parts) {
    sessions.push(this);
  }

  /** The player's switch: off at once, on at the next frame of play. */
  ask(): void {
    if (this.on) return this.stop();
    this.wanted = !this.wanted && this.parts.enabled();
    this.parts.changed?.();
  }

  /** The same by a key; `inPlay`: one pressed while the game holds the world is not heard. */
  toggle(key: Action | null, inPlay = false): void {
    key?.pressed.on(() => { if (!inPlay || playing()) this.ask(); });
  }

  /** Runs `act` for a press while the editor has the view, at the next frame: a press that opened a menu is the menu's. */
  press(key: Action | null, act: () => void): void {
    key?.pressed.on(() => { if (this.on && !this.held && playing()) this.presses.push(act); });
  }

  private start(): void {
    this.wanted = false;
    for (const other of sessions) if (other !== this) other.stop(`${this.name} started`);
    if (!flyStart(this.who)) {
      log.warn(`${this.name}: off (the view is another mod's)`);
      say(`Another mod has the camera: the ${this.name} stays off.`);
    } else {
      this.on = true;
      this.faults = 0;
      log.info(`${this.name}: on`);
      this.parts.taken();
    }
    this.parts.changed?.();
  }

  stop(why = "", tell = ""): void {
    this.wanted = false;
    if (this.on) {
      this.on = this.held = false;
      this.presses = [];
      flyStop(this.who);
      this.look(null);
      this.parts.clear();
      this.parts.ended();
      log.info(`${this.name}: off${why && ` (${why})`}`);
      if (tell) say(tell);
    }
    this.parts.changed?.();
  }

  /** The view given back for as long as the game holds the world. */
  hold(): void {
    if (!this.on || this.held) return;
    this.held = true;
    this.presses = [];
    flyStop(this.who);
    this.look(null);
    this.parts.draw(null);
  }

  // (a ray still in flight belongs to the old view: reset leaves it unanswered)
  private look(at: Vec3 | null): void {
    this.at = at;
    if (!at) this.aim.reset();
  }

  /** Each frame: `here` is the map, null over a load and while the event is off. */
  frame(here: string | null, dt: number): void {
    if (here !== this.map) {
      this.map = here;
      if (this.on || this.wanted) this.stop("the map changed");
    }
    if ((this.on || this.wanted) && !this.parts.enabled()) this.stop("editing is not allowed");
    if (!here || !playing()) return this.hold();
    try {
      if (this.wanted) this.start();
      if (!this.on) return;
      if (this.held) {
        this.held = false;
        if (!flyStart(this.who)) return this.stop("the view is another mod's", `Another mod took the camera: the ${this.name} is off.`);
        this.parts.taken();
      }
      for (const act of this.presses.splice(0)) act();
      if (!this.on) return;
      flyStep(dt);
      this.aim.cast();
      this.parts.before?.();
      this.at = this.aim.target();
      this.parts.draw(this.at);
      this.faults = 0;
    } catch (e) {
      // (a shape gone stale is made again by the next frame; a view that is gone fails every frame)
      log.warn(`${this.name}: ${e}`);
      this.parts.clear();
      if (++this.faults >= FAULTS) this.stop("it kept failing", `The ${this.name} lost its view and is off.`);
    }
  }
}
