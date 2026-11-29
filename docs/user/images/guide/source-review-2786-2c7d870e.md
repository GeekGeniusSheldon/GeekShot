# Pause in background: guide image source review

Retain `settings-graphics.png` at `2c7d870e`. Compared with the reviewed revision `d6a19a6e`,
`gameplay.cpp` publishes the Pause in background value atomically from its change hook, and
`vk_menu.cpp` and `vk_menu.h` define and initialize that published value. These changes do not
alter the pictured Graphics rows, selected Quality preset help, tabs or navigation described in
the guide. The image and capture provenance are unchanged. No new fixture render was performed.
