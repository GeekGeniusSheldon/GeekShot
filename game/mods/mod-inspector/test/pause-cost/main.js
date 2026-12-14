// Real registrations exercise inspectPause's snapshot, including actions outside the visible list.
import { createPausePage, Pressable, Text, h } from "longshot/ui";

for (let i = 0; i < 16; i++) {
  const page = createPausePage({ id: "page-" + i, label: "Journal " + i });
  const label = "Open journal " + i;
  page.mount(h(Pressable, { label, onPress() {} }, h(Text, null, label)));
  for (let j = 0; j < (i === 0 ? 40 : 8); j++)
    page.addFooterButton({ label: "Inspect entry " + j });
}
