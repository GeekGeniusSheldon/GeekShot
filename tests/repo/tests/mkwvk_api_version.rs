//! `MKWVK_API_VERSION` (gpu/vk/vk_api.h) is a hash of the header the builder computes, not a number that grows: no
//! code compares it in order, a host's or a renderer's `version` against a number or the macro with `<` or `>`. The
//! host and the renderer are of one version (mkwvk_init refuses another), so a member is used when it is set.
use regex::Regex;
use repo_checks::{Failures, line_of, read_lossy, walk};

#[test]
fn no_code_compares_the_renderer_interfaces_version_in_order() {
    let ordered = Regex::new(
        r"\b(?:host|vk|r|h|renderer)\s*->\s*version\s*(?:<|>)|(?:<|>)=?\s*MKWVK_API_VERSION\b|\bMKWVK_API_VERSION\s*(?:<|>)",
    )
    .unwrap();
    let mut bad = Failures::default();
    for top in ["host", "gpu/vk", "game", "tests/support"] {
        for f in walk(
            top,
            &[".c", ".cpp", ".h", ".hpp", ".inc"],
            &["third_party", "eden", "sirit", "target", "node_modules"],
        ) {
            let text = read_lossy(&f);
            for m in ordered.find_iter(&text) {
                bad.add(format!("{f}:{}: {}", line_of(&text, m.start()), m.as_str()));
            }
        }
    }
    bad.assert_none("MKWVK_API_VERSION is a hash: compare it with == or != only");
}
