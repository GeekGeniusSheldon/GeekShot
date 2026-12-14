import { createPausePage } from "longshot/ui";

const notes = createPausePage({ id: "notes", label: "Notes" }, { before: "items" });
notes.addFooterButton({ label: "Read note", button: "zr" }).setEnabled(false);
notes.addFooterButton({ label: "New entry" }).setVisible(false);
notes.setLabel("Journal");
createPausePage({ id: "drafts", label: "Drafts" }, { before: "items" }).setVisible(false);
