//! The text of a load or store with a register offset: the shift its S bit (bit 12) asks for, and none without it.

/// Words made up here (S clear), their text, and their text with S set.
const REGISTER_OFFSETS: &[(u32, &str, &str)] = &[
    // integer
    (0xf865_6883, "ldr x3, [x4, x5]", "ldr x3, [x4, x5, lsl #3]"),
    (0xb825_6883, "str w3, [x4, x5]", "str w3, [x4, x5, lsl #2]"),
    (0x7865_6883, "ldrh w3, [x4, x5]", "ldrh w3, [x4, x5, lsl #1]"),
    (0x3865_6883, "ldrb w3, [x4, x5]", "ldrb w3, [x4, x5, lsl #0]"),
    (0xb8bf_6be3, "ldrsw x3, [sp, xzr]", "ldrsw x3, [sp, xzr, lsl #2]"),
    (0xf8a5_6880, "prfm pldl1keep, [x4, x5]", "prfm pldl1keep, [x4, x5, lsl #3]"),
    // floating point
    (0x7c65_6883, "ldr h3, [x4, x5]", "ldr h3, [x4, x5, lsl #1]"),
    (0xbc65_6883, "ldr s3, [x4, x5]", "ldr s3, [x4, x5, lsl #2]"),
    (0xfc25_6883, "str d3, [x4, x5]", "str d3, [x4, x5, lsl #3]"),
    // SIMD
    (0x3c65_6883, "ldr b3, [x4, x5]", "ldr b3, [x4, x5, lsl #0]"),
    (0x3ce5_6883, "ldr q3, [x4, x5]", "ldr q3, [x4, x5, lsl #4]"),
    (0x3ca5_6883, "str q3, [x4, x5]", "str q3, [x4, x5, lsl #4]"),
    // the extended indexes
    (0xf865_4883, "ldr x3, [x4, w5, uxtw]", "ldr x3, [x4, w5, uxtw #3]"),
    (0xf865_c883, "ldr x3, [x4, w5, sxtw]", "ldr x3, [x4, w5, sxtw #3]"),
    (0xf865_e883, "ldr x3, [x4, x5, sxtx]", "ldr x3, [x4, x5, sxtx #3]"),
    (0x3865_4883, "ldrb w3, [x4, w5, uxtw]", "ldrb w3, [x4, w5, uxtw #0]"),
    (0x3ce5_c883, "ldr q3, [x4, w5, sxtw]", "ldr q3, [x4, w5, sxtw #4]"),
];

#[test]
fn a_register_offset_shows_the_shift_the_instruction_has() {
    for &(word, plain, shifted) in REGISTER_OFFSETS {
        for (w, text) in [(word, plain), (word | 1 << 12, shifted)] {
            assert_eq!(a64::decode(w).expect("a load or store").to_string(), text, "{w:#010x}");
        }
    }
}
