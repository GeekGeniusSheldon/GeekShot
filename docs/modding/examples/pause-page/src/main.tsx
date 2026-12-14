import { createPausePage } from "longshot/ui";

// An empty pause page uses the game's shared body and Back prompt.
createPausePage({ id: "test", label: "Test" }, { after: "equipment" });
