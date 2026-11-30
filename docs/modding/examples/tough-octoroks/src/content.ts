// Tough Octoroks' content module (docs/modding/content.md#typed-patches): one typed patch, made at the start, giving
// every Octorok twelve life. A patch that never changes is simpler as a patches/ file; patch() is for one made from
// the mod's settings or from what an earlier session read. It needs the permission content.patch.

import { patch } from "longshot/content";

patch({
  target: "Component/EnemyParam/Octorok.game__component__EnemyParam.bgyml",
  ops: [{ op: "set", path: "Life", value: 12 }],
});
