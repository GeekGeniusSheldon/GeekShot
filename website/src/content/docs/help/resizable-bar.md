---
title: Resizable BAR
description: What Resizable BAR is, how much Longshot can lose without it on a PC with a separate graphics card, how to check it, and how to turn it on in the BIOS.
---

**Resizable BAR** (AMD calls it **Smart Access Memory**) lets the processor reach all of a separate graphics card's
memory, instead of a window of 256 MB. It is a setting of your PC's BIOS (UEFI), not of Windows or Linux, and many
motherboards ship with it off.

Without it, Longshot can run much slower. One player's Radeon RX 6700 XT ran at 18 to 47 FPS with it off; with it on,
the same PC held 60 FPS, its frame rate cap, everywhere.

Only PCs with a **separate graphics card** need it. Handhelds and PCs without one (Steam Deck, an AMD APU) share the main
memory with their graphics, so there is nothing to turn on.

## Check whether it is on

- **The launcher**, from the version with the Resizable BAR banner, shows the banner on its home page when it is off.
  An older launcher shows none: check one of the ways below.
- **The game's log** (`longshot_log.txt`) says it near the top, in the line that starts with `vk: policy: facts`:
  `resizable BAR 1` is on, `resizable BAR 0` is off. It reads the graphics card the game runs on, and says `0` on every
  PC without a separate graphics card, where it doesn't matter.
- **Windows:** [GPU-Z](https://www.techpowerup.com/gpuz/) shows **Resizable BAR: Enabled** or **Disabled**. On an NVIDIA
  card, the **NVIDIA Control Panel** shows it under **System Information**.
- **Linux:** run `lspci -v | grep -A12 -E "VGA|3D|Display"`, and find your graphics card among the devices it lists (a
  laptop lists its separate card as a *3D controller*). One of that card's `Memory at ... prefetchable` lines shows the
  size of its video memory (`[size=16G]`, `[size=12G]`, ...) when it is on, and `[size=256M]` when it is off.

## Turn it on

:::caution
**Before you change anything:**

- **Windows with BitLocker or Device Encryption:** a BIOS update or a change to these settings can make Windows ask
  for its recovery key at the next start. Make sure you can get that key from another device (it is usually in your
  Microsoft account), or suspend BitLocker first as Microsoft or your PC's maker describes.
- **Note the settings you change** (a photo of the screen is enough). To undo the change, set those back to what they
  were. Don't load the BIOS defaults instead: they can reset other settings your PC needs to start.
- **Turning off CSM** (step 4) works only when every system on the PC starts in UEFI mode: one installed in *Legacy*
  mode would no longer start. Check step 1 first.
:::

1. **Check that your PC starts in UEFI mode**, which Resizable BAR needs. Windows: run `msinfo32`; **BIOS Mode** must
   say **UEFI**. Linux: `[ -d /sys/firmware/efi ] && echo UEFI || echo legacy`. If it says *Legacy*, stop here. With
   two systems on the PC, check each one.
2. **Update the BIOS if the option is missing in step 4.** Older BIOS versions don't have it. Your motherboard maker's
   support page has the update and its instructions.
3. **Open the BIOS**: press <kbd>Del</kbd> or <kbd>F2</kbd> right after switching the PC on, and switch to its
   advanced mode if it has one (often <kbd>F7</kbd>).
4. **Set three options:**
   - **Above 4G Decoding**: Enabled.
   - **Re-Size BAR Support**: Enabled or Auto. Some boards call it *Smart Access Memory* or, on ASRock, *Clever Access
     Memory*.
   - **CSM** (Compatibility Support Module), usually on the **Boot** page: Disabled.
5. **Save and restart** (often <kbd>F10</kbd>), then check again as above.

Where the options usually are:

| Motherboard | Above 4G Decoding and Re-Size BAR |
|---|---|
| ASUS | **Advanced** → **PCI Subsystem Settings** ([ASUS's guide](https://www.asus.com/US/support/FAQ/1046107)) |
| MSI | **Settings** → **Advanced** → **PCI Subsystem Settings** ([MSI's guide](https://www.msi.com/faq/faq-4197)) |
| Gigabyte | **Settings** → **IO Ports** |
| ASRock | **Advanced** → **Chipset Configuration** |

## When you can't turn it on

- **NVIDIA GeForce GTX 10 and 16 series and RTX 20 series** cards don't support it. Some early RTX 30 series cards need
  a firmware update from the card's maker first.
- **Some motherboards** never got it in a BIOS update, and many **laptops** have it fixed by their maker. If the option
  isn't there after a BIOS update, your board or processor doesn't offer it.

Longshot still runs without it, but it can be much slower.
[Low FPS](/help/#low-fps-or-it-slows-down-after-a-while) has the other things to check.

Still stuck? [Ask on Discord](https://discord.gg/magicbean) or [report a problem](/help/report/), with your
motherboard, your graphics card and your `longshot_log.txt`.
