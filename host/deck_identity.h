/* (longshot) Which Steam Deck the machine says it is, from its own identity rather than from what its graphics driver
   answers by. The firmware carries the model as a DMI/SMBIOS name: the LCD Deck's is "Jupiter", the OLED's "Galileo", with
   sys_vendor "Valve" - the same pair Valve's own Deck updater reads (jupiter-hw-support's is_steamdeck: board_vendor Valve
   and board_name Jupiter or Galileo), what Steam's own content system reads out of /sys/devices/virtual/dmi/id/, and what
   the Deck installers and distro scripts check. Linux exposes it world-readable, so no root and no helper are needed;
   where the folder is not there at all (Windows, most containers and VMs) the read simply fails and the caller falls back
   to the renderer's own name (gpu_clock.h deck_variant).
   What it is good for, and what it is not: it names the device, so it survives a driver that renames the GPU, and it tells
   the LCD from the OLED, which the PCI id does not. The name is matched whole and the maker on the firmware has to say
   Valve, both as Valve's own updater does, so a desktop board that carries one of these words keeps its own picture. It
   does not say anything about the GPU: a policy about the render node (the clock rules, gpu/vk/vk_gpu_clock.cpp) still has
   to look at the card itself, and a player who spoofs these files - there are shims for it, vendor included - is choosing
   the Deck's picture, not fooling anything else.
   Pure apart from deck_identity_read's one file read: host/tests/display/video_order.c compiles the name half. */
#pragma once

#include <stdio.h>
#include <string.h>

typedef enum DeckIdentity {
    DECK_ID_UNKNOWN = 0,   /* (the machine did not say, or said something that is not a Deck) */
    DECK_ID_LCD = 1,       /* (the LCD Deck, "Jupiter") */
    DECK_ID_OLED = 2       /* (the OLED Deck, "Galileo") */
} DeckIdentity;

/* (does the text at hand say this whole word, over ASCII case, and nothing else after it but the whitespace the kernel
   puts there? Folded by hand so no locale and no signed-char trap decides what a Deck is) */
static inline int deck_word_is(const char *at, const char *word) {
    for (const char *w = word; *w; ++w, ++at) {
        char a = *at, b = *w;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    while (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t') ++at;
    return *at == 0;   /* (the model alone: "Jupiter X300" says something else) */
}

/* Which Deck a reported model name is, and no other machine's. Matched whole, not as a substring: the folder gives the
   model alone ("Jupiter", with the kernel's newline after it), so a desktop board whose name merely carries one of these
   words - boards have been sold as "Jupiter X300" - is not this machine and keeps its own picture. Case is folded, since
   the value comes from firmware that has been rewritten by hand */
static inline DeckIdentity deck_identity_name(const char *product) {
    if (!product) return DECK_ID_UNKNOWN;
    if (deck_word_is(product, "Jupiter")) return DECK_ID_LCD;
    if (deck_word_is(product, "Galileo")) return DECK_ID_OLED;
    return DECK_ID_UNKNOWN;
}

/* Who the firmware says made the machine: 1 where either vendor file says Valve, and 1 where neither file can be read
   (Windows, a container, most VMs: there is nothing there to contradict the model name, and the caller falls back to the
   renderer's own name); 0 only where a readable vendor says someone else, which is exactly what a desktop board named
   Jupiter is. Valve's own Deck updater asks the same pair (jupiter-hw-support is_steamdeck: board_vendor Valve with
   board_name Jupiter or Galileo), and on a measured LCD Deck sys_vendor and board_vendor both read "Valve" */
static inline int deck_vendor_is_valve(void) {
    const char *const paths[] = {"/sys/devices/virtual/dmi/id/sys_vendor", "/sys/devices/virtual/dmi/id/board_vendor"};
    int readable = 0;
    for (unsigned i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        char vendor[64] = {0};
        const size_t n = fread(vendor, 1, sizeof vendor - 1, f);
        fclose(f);
        if (!n) continue;
        readable = 1;
        if (deck_word_is(vendor, "Valve")) return 1;
    }
    return !readable;   /* (nothing readable that says otherwise) */
}

/* The machine's own answer, read once at start-up: the model its firmware carries, and the maker that has to agree with
   it. DECK_ID_UNKNOWN where the folder is not there or cannot be read (Windows, a container, most VMs), and where the
   maker named on the firmware is not Valve */
static inline DeckIdentity deck_identity_read(void) {
    if (!deck_vendor_is_valve()) return DECK_ID_UNKNOWN;
    FILE *f = fopen("/sys/devices/virtual/dmi/id/product_name", "r");
    if (!f) return DECK_ID_UNKNOWN;
    char name[64] = {0};
    const size_t n = fread(name, 1, sizeof name - 1, f);
    fclose(f);
    return n ? deck_identity_name(name) : DECK_ID_UNKNOWN;
}

/* Whether the machine's firmware names a computer that is not a Steam Deck: a vendor that answered and is not Valve, or
   a product that answered and is not the LCD's or the OLED's model (a board named "Jupiter X300", say). 0 where the
   firmware folder is unreadable (Windows, most containers and VMs) or where it names a Deck. Unlike deck_identity_read
   this separates "no answer" from "another machine", so a caller that must not let a GPU's own name overrule another
   machine's firmware (the clock rules, gpu_clock.h measured_deck) can ask it. Read once at start-up, as the above is. */
static inline int deck_firmware_names_other(void) {
    const char *const vendors[] = {"/sys/devices/virtual/dmi/id/sys_vendor", "/sys/devices/virtual/dmi/id/board_vendor"};
    for (unsigned i = 0; i < sizeof vendors / sizeof vendors[0]; i++) {
        FILE *f = fopen(vendors[i], "r");
        if (!f) continue;
        char vendor[64] = {0};
        const size_t n = fread(vendor, 1, sizeof vendor - 1, f);
        fclose(f);
        // (either readable vendor that names someone else is a contradiction: a mixed pair, such as LENOVO with a
        // Valve board, is not the Deck whatever the other names)
        if (n && !deck_word_is(vendor, "Valve")) return 1;
    }
    FILE *f = fopen("/sys/devices/virtual/dmi/id/product_name", "r");
    if (!f) return 0;
    char name[64] = {0};
    const size_t n = fread(name, 1, sizeof name - 1, f);
    fclose(f);
    return n && deck_identity_name(name) == DECK_ID_UNKNOWN;
}
