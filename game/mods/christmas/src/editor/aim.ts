// Where an editor points: a ray from the middle of its view to the game's collision, a frame or more behind the camera.
import camera from "longshot/camera";
import world from "longshot/world";
import log from "longshot/log";
import type { Vec3 } from "longshot";
import { flyView } from "./fly.ts";

const FIRST = 6;   // metres along the view the target stands at before a ray has met anything

export class Aim {
  view: { eye: Vec3; dir: Vec3 } | null = null;         // the camera's ray this frame
  hit: { at: Vec3; distance: number } | null = null;    // where the last ray met the collision (out from it); null: nothing
  held: number | null = null;                           // metres along the view the target is held at; null: on the hit
  private last = FIRST;                                 // ...where the ray meets nothing: the last distance it had
  private casting = false;
  // Which view the ray in flight belongs to: its answer comes a frame or more later, and the game can take its view back
  // in between. An answer from the old camera must not become the point the next press places at.
  private gen = 0;

  /** `out`: metres out from the surface the target stands; `onTop`: ...and above a top (a railing's, a ledge's). */
  constructor(readonly who: string, readonly reach: number, readonly out: number, readonly onTop = 0) {}

  /** The view given back, or another map: nothing aimed at, and a ray still in flight is not answered. */
  reset(): void {
    this.hit = null;
    this.held = null;
    this.gen++;
  }

  /** Metres along the view the target stands at now. */
  distance(): number { return this.held ?? this.hit?.distance ?? this.last; }

  /** Holds the target at a distance along the view, off the collision. */
  hold(distance: number): void { this.held = Math.min(this.reach, Math.max(0.5, distance)); }

  /** The target: held along the view, else on what the ray met, else at the last distance along the view. */
  target(): Vec3 | null {
    if (!this.view) return null;
    if (this.held === null && this.hit) return this.hit.at;
    const { eye, dir } = this.view, d = this.distance();
    return { x: eye.x + dir.x * d, y: eye.y + dir.y * d, z: eye.z + dir.z * d };
  }

  /** Each frame: the view as it is now, and the next ray once the last is answered. */
  cast(): void {
    const cam = flyView() ?? camera.state();
    if (!cam) {
      this.view = null;
      return;
    }
    const eye = cam.position;
    const d = { x: cam.target.x - eye.x, y: cam.target.y - eye.y, z: cam.target.z - eye.z };
    const l = Math.hypot(d.x, d.y, d.z);
    if (l < 1e-6) return;
    const dir = { x: d.x / l, y: d.y / l, z: d.z / l }, far = this.reach;
    this.view = { eye, dir };
    if (this.casting) return;
    this.casting = true;
    const gen = ++this.gen;
    world.ray(eye, { x: eye.x + dir.x * far, y: eye.y + dir.y * far, z: eye.z + dir.z * far }, { characters: false }).then((h) => {
      this.casting = false;
      if (gen !== this.gen || h === null) return;
      if (!h.hit || !h.normal) {
        this.hit = null;
        return;
      }
      const p = h.position, n = h.normal, up = n.y > 0.6 ? this.onTop : 0;
      this.hit = { at: { x: p.x + n.x * this.out, y: p.y + n.y * this.out + up, z: p.z + n.z * this.out }, distance: h.distance };
      this.last = h.distance;
    }, (e) => {
      this.casting = false;
      log.warn(`${this.who}: ray: ${e}`);
    });
  }
}
