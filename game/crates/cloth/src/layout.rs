//! Build e0f3ccfa's addresses the callbacks read (docs/dev/reference/hooks.md: a callback naming an address belongs to
//! the build whose table names its site; a second build's table brings its own values for these).

/// The game builds whose constants below were read from the lifted code. The kernels read the solver's constants and
/// the image's jump tables by address, so a build nobody read runs the whole cloth lifted (lib.rs's `constants_read`).
/// Build b2881798 keeps these elsewhere: its bending pass f_81c54980 reads the constants cell at 0x84c8_57d8, which
/// points at a table at 0x83e9_1bb0, and its jump tables are not where 1.1.1's are. Read them through, check the
/// kernels against that build, and add its id here.
pub(crate) const CHECKED_BUILDS: [&str; 1] = ["e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"];

/// The bending pass: `cloth.bend`'s function, run whole from its callback (check mode, and the rest of a call done in
/// part).
pub(crate) const BEND_FN: u64 = 0x81c7_f880;
/// The skinned-anchor pass: `cloth.anchor`'s (check mode).
pub(crate) const ANCHOR_FN: u64 = 0x81c7_bd00;
/// Prepare Matrices: `cloth.matrices`' (check mode).
pub(crate) const PM_FN: u64 = 0x81cd_ff40;
/// The solver's constants: a pointer the game keeps (`[+0x50]`, `[+0x60]`, `[+0x160]`, `[+0x250]` read at run time).
pub(crate) const TABLE_PTR: u64 = 0x84ca_4680;
/// The image's 16-byte lane mask the capsule's and the sphere's contact dispatch read.
pub(crate) const CAP_MASK_CONST: u64 = 0x83e4_0bc0;
/// The image's four 15-entry u16 jump tables of the capsule's mode 0 (0x78 bytes).
pub(crate) const CAP_TABLES: u64 = 0x83eb_8814;
/// The image's four 15-entry u16 jump tables of the sphere's mode 0 (0x78 bytes).
pub(crate) const SPH_TABLES: u64 = 0x83eb_9624;
