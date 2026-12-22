// The Christmas event: snow lying (src/snow/lying.ts) and falling (src/snow/storm.ts), strings of lights and their helper
// (src/lights/), and the props with Build mode (src/props/).
//
// While the event is off (src/event.ts) every part sees no map, as over a load: all of it goes and the editors are put
// away. The event's welcome is system/seasonal-events'.
import game, { update } from "longshot/game";
import camera from "longshot/camera";
import { eventOn, followSwitch } from "./event.ts";
import { flyView } from "./editor/fly.ts";
import { updateHelper } from "./lights/helper.ts";
import { updateLights } from "./lights/strings.ts";
import { updateBuilder } from "./props/builder.ts";
import { updateProps } from "./props/hang.ts";
import { updateLying } from "./snow/lying.ts";
import { updateStorm } from "./snow/storm.ts";

followSwitch();
update.on((f) => {
  const g = game.state();
  const here = g.loading || !eventOn() ? null : g.map;
  updateHelper(here, f.dt);
  updateBuilder(here, f.dt);
  updateLights(here, here ? (flyView()?.position ?? camera.state()?.position ?? null) : null);
  updateProps(here, g, f.dt);
  updateStorm(here, g, f.dt);
  updateLying(here, g);
});
