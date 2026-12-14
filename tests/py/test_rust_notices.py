# scripts/rust_notices.py, the Rust crates' licence notices, over fake crates in a temporary folder (no cargo, no network,
# no game): which crates ship, which licences pass, the branch taken and the texts each crate gets.
from tests.py.support import ROOT, load
import contextlib
import io
import shutil
import tempfile
import unittest
import unittest.mock
from pathlib import Path

rn = load(ROOT / "scripts" / "rust_notices.py", "rust_notices")

# (the clauses scripts/rust_notices.py's SIGNATURES read, as the licences' texts wrap them)
MIT = ("MIT License\n\nCopyright (c) 2020 Someone\n\nPermission is hereby granted, free of charge, to any person\n"
       "obtaining a copy of this software ... to deal in the Software without restriction, ...\n\n"
       "The above copyright notice and this permission notice shall be included in\nall copies.\n")
APACHE = ("                              Apache License\n                        Version 2.0, January 2004\n\n"
          "   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION\n")
BSD3 = ("Copyright (c) 2020 Someone\n\nRedistribution and use in source and binary forms, with or without\n"
        "3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or\n"
        "   promote products derived from this software\n")
ISC = ("Copyright (c) 2020 Someone\n\nPermission to use, copy, modify, and/or distribute this software for any\n"
       "purpose with or without fee is hereby granted, provided that the above\ncopyright notice and this permission "
       "notice appear in all copies.\n")
HEADER = "// Copyright (c) 2021 Someone\n//! A crate\n"


class Licences(unittest.TestCase):
    def test_an_expression_passes_only_with_licences_longshot_ships(self):
        for ok in ["MIT", "MIT OR Apache-2.0", "MIT/Apache-2.0", "(MIT OR Apache-2.0) AND Unicode-3.0",
                   "Apache-2.0 WITH LLVM-exception", "GPL-3.0-only OR LicenseRef-Slint-Royalty-free-2.0",
                   "Zlib OR GPL-2.0-only"]:
            self.assertTrue(rn.satisfied(ok), ok)
        for bad in ["GPL-2.0-only", "AGPL-3.0-only", "LicenseRef-Proprietary", "MIT AND GPL-2.0-only", "", "MIT OR",
                    "(MIT", "MIT)"]:
            self.assertFalse(rn.satisfied(bad), bad)

    def test_an_expression_is_its_branches(self):
        self.assertEqual(rn.branches("(MIT OR Apache-2.0) AND Unicode-3.0"),
                         [["MIT", "Unicode-3.0"], ["Apache-2.0", "Unicode-3.0"]])
        self.assertEqual(rn.branches("MIT OR (Zlib AND ISC)"), [["MIT"], ["Zlib", "ISC"]])


class Crates(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="rust-notices-"))
        self.addCleanup(shutil.rmtree, self.dir, True)

    def crate(self, name, licence, files=None, version="1.0.0", lib="//! A crate\n"):
        top = self.dir / "registry" / ("%s-%s" % (name, version))
        (top / "src").mkdir(parents=True)
        (top / "Cargo.toml").write_text("[package]\n")
        (top / "src" / "lib.rs").write_text(lib)
        for n, text in (files or {}).items():
            (top / n).write_text(text)
        return {"name": name, "version": version, "license": licence, "license_file": None, "repository": None,
                "manifest_path": str(top / "Cargo.toml"), "lib": str(top / "src" / "lib.rs")}

    def taken(self, pkg):
        """The branch taken and, for each of its licences, the file covering it (None: the standard text), or why none"""
        got, why = rn.choose(str(ROOT), pkg, rn.texts(pkg))
        return (got[0], [(x, n) for x, n, _ in got[1]]) if got else why

    def test_a_licence_longshot_may_not_ship_fails_naming_the_crate(self):
        planted = self.crate("planted", "GPL-2.0-only", {"LICENSE": "GNU GENERAL PUBLIC LICENSE\nVersion 2\n"})
        good = self.crate("good", "MIT", {"LICENSE-MIT": MIT})
        text, problems = rn.render(str(ROOT), [good, planted])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("planted 1.0.0: GPL-2.0-only is no licence Longshot ships", problems[0])
        self.assertIn("good 1.0.0\n  licence: MIT\n", text)

    def test_a_branch_is_taken_whole_and_each_of_its_licences_needs_a_text(self):
        # (MIT has a standard text, BSD-3-Clause none: no branch can be taken)
        bare = self.crate("bare", "(MIT OR Apache-2.0) AND BSD-3-Clause", lib=HEADER)
        _, problems = rn.render(str(ROOT), [bare])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("no text for BSD-3-Clause", problems[0])
        # (its own BSD file: the branch is taken, MIT's standard text with its copyright line, the choice written down)
        whole = self.crate("whole", "(MIT OR Apache-2.0) AND BSD-3-Clause", {"LICENSE-BSD": BSD3}, lib=HEADER)
        text, problems = rn.render(str(ROOT), [whole])
        self.assertEqual(problems, [])
        self.assertIn("(taken: MIT AND BSD-3-Clause)", text)
        self.assertIn("MIT's standard text: its package has none; Copyright (c) 2021 Someone", text)

    def test_one_file_is_the_text_of_one_licence_of_an_and(self):
        # (a LICENSE holding MIT's and Apache-2.0's texts, for MIT AND Apache-2.0: one of them; the other its standard
        # text, with the crate's copyright line)
        both = self.crate("both", "MIT AND Apache-2.0", {"LICENSE": MIT + "\n" + APACHE}, lib=HEADER)
        self.assertEqual(self.taken(both), (["MIT", "Apache-2.0"], [("MIT", "LICENSE"), ("Apache-2.0", None)]))
        # (without a copyright line for that standard text: a failure)
        bare = self.crate("bare", "MIT AND Apache-2.0", {"LICENSE": MIT + "\n" + APACHE})
        _, problems = rn.render(str(ROOT), [bare])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("takes Apache-2.0's standard text", problems[0])
        # (two files, each its own licence's: both its own)
        two = self.crate("two", "MIT AND Apache-2.0", {"LICENSE-MIT": MIT, "LICENSE-APACHE": APACHE})
        self.assertEqual(self.taken(two), (["MIT", "Apache-2.0"], [("MIT", "LICENSE-MIT"), ("Apache-2.0", "LICENSE-APACHE")]))

    def test_a_licence_file_alone_covers_no_other_licence_of_an_and(self):
        # (LICENSE-MIT alone for MIT AND ISC: ISC has no standard text, nothing covers it)
        alone = self.crate("alone", "MIT AND ISC", {"LICENSE-MIT": MIT}, lib=HEADER)
        self.assertIn("no text for ISC", self.taken(alone))
        # (an ISC file that also says MIT's words: still ISC's alone, MIT from its standard text)
        isc = self.crate("isc", "MIT AND ISC", {"LICENSE-ISC": ISC + "\n" + MIT}, lib=HEADER)
        self.assertEqual(self.taken(isc), (["MIT", "ISC"], [("MIT", None), ("ISC", "LICENSE-ISC")]))
        # (one LICENSE holding both full texts, named for neither: given to ISC, which has no standard text, and MIT
        # from its standard text with the crate's copyright line; not to MIT, leaving ISC with none)
        both = self.crate("both-isc", "MIT AND ISC", {"LICENSE": MIT + "\n" + ISC}, lib=HEADER)
        self.assertEqual(rn.kinds("LICENSE", MIT + "\n" + ISC), {"MIT", "ISC"})
        self.assertEqual(self.taken(both), (["MIT", "ISC"], [("MIT", None), ("ISC", "LICENSE")]))
        _, problems = rn.render(str(ROOT), [both])
        self.assertEqual(problems, [])
        # (with a file of each: both its own)
        two = self.crate("two-isc", "MIT AND ISC", {"LICENSE": MIT + "\n" + ISC, "LICENSE-ISC": ISC}, lib=HEADER)
        self.assertEqual(self.taken(two), (["MIT", "ISC"], [("MIT", "LICENSE"), ("ISC", "LICENSE-ISC")]))

    def test_a_file_named_for_one_licence_is_no_text_of_another(self):
        # (LICENSE-MIT holding ISC's text: its name and its words disagree, it is neither's)
        named = self.crate("named", "ISC", {"LICENSE-MIT": ISC})
        self.assertIn("no text for ISC", self.taken(named))
        self.assertEqual(rn.kinds("LICENSE-APACHE", MIT), set())
        self.assertEqual(rn.kinds("LICENSE-MIT", MIT + "\n" + APACHE), {"MIT"})
        self.assertEqual(rn.kinds("LICENSE", MIT + "\n" + APACHE), {"MIT", "Apache-2.0"})

    def test_a_file_that_names_a_licence_without_its_text_covers_nothing(self):
        for licence, words in [("BSD-3-Clause", "Licensed under the BSD 3-Clause License: redistribution and use in "
                                                "source and binary forms are permitted.\n"),
                               ("bzip2-1.0.6", "This crate binds bzip2.\n"),
                               ("CC0-1.0", "Dedicated to the public domain (CC0).\n"),
                               ("Unicode-3.0", "Data from the Unicode Character Database.\n")]:
            loose = self.crate("loose-" + licence.lower(), licence, {"LICENSE": words}, lib=HEADER)
            self.assertIn("no text for %s" % licence, self.taken(loose), licence)
        # (Apache-2.0 named, its text not there: the standard text)
        apache = self.crate("apache", "Apache-2.0", {"LICENSE": "Licensed under the Apache License, Version 2.0\n"},
                            lib=HEADER)
        self.assertEqual(self.taken(apache), (["Apache-2.0"], [("Apache-2.0", None)]))
        # (BSD-3's third clause as some write it: still BSD-3's text)
        worded = BSD3.replace("Neither the name of the copyright holder nor the names of its contributors",
                              "The names of the contributors")
        self.assertEqual(rn.kinds("LICENSE", worded), {"BSD-3-Clause"})
        self.assertEqual(rn.kinds("LICENSE", BSD3.replace("may be used to endorse", "")), {"BSD-2-Clause"})

    def test_a_copyright_line_is_the_crates_own_never_its_readmes(self):
        readme = self.crate("readme", "MIT", {"README.md": "Copyright (c) 2010 Someone Else, whose work it ports\n"})
        _, problems = rn.render(str(ROOT), [readme])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("COPYRIGHTS", problems[0])
        own = self.crate("own", "MIT", {"README.md": "Copyright (c) 2010 Someone Else\n"}, lib=HEADER)
        text, problems = rn.render(str(ROOT), [own])
        self.assertEqual(problems, [])
        self.assertIn("its package has none; Copyright (c) 2021 Someone)", text)

    def test_a_notice_alone_is_no_licence_text(self):
        only = self.crate("only", "ISC", {"NOTICE": "This product includes software by Someone.\n"})
        _, problems = rn.render(str(ROOT), [only])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("no text for ISC", problems[0])
        # (MIT has a standard text, but no copyright line is known: still a failure, naming what to add)
        mit = self.crate("mit", "MIT", {"NOTICE": "This product includes software by Someone.\n"})
        _, problems = rn.render(str(ROOT), [mit])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("COPYRIGHTS", problems[0])

    def test_each_text_is_written_once_and_without_spaces_at_line_ends(self):
        a = self.crate("a", "MIT OR Apache-2.0", {"LICENSE-MIT": MIT + "end   \n", "LICENSE-APACHE": APACHE})
        b = self.crate("b", "MIT", {"LICENSE": MIT + "end\n"})
        text, problems = rn.render(str(ROOT), [a, b])
        self.assertEqual(problems, [])
        self.assertEqual(text.count("Permission is hereby granted"), 1, "a text once")
        self.assertNotIn(" \n", text)

    def test_a_copyright_line_comes_from_the_table_for_its_version_alone(self):
        rn.COPYRIGHTS["tabled 2.0.0"] = ("Copyright (c) 2019 Upstream", "https://example.org/tabled/LICENSE")
        self.addCleanup(rn.COPYRIGHTS.pop, "tabled 2.0.0")
        text, problems = rn.render(str(ROOT), [self.crate("tabled", "MIT", version="2.0.0")])
        self.assertEqual(problems, [])
        self.assertIn("Copyright (c) 2019 Upstream (https://example.org/tabled/LICENSE)", text)
        _, problems = rn.render(str(ROOT), [self.crate("tabled", "MIT", version="2.0.1")])
        self.assertEqual(len(problems), 1, "another version: read again")

    def test_a_failed_check_writes_nothing(self):
        out = self.dir / "out" / "rust-crates.txt"
        bad = [self.crate("planted", "GPL-2.0-only", {"LICENSE": "GPL\n"})]
        good = [self.crate("good", "MIT", {"LICENSE": MIT})]
        orig = rn.collect
        self.addCleanup(setattr, rn, "collect", orig)
        for crates, code, written in [(bad, 1, False), (good, 0, True)]:
            rn.collect = lambda root, c=crates: c
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(rn.main(["--out", str(out), "--root", str(ROOT)]), code)
            self.assertEqual(out.exists(), written)

    def test_the_crates_are_each_roots_tree_per_platform_crates_io_alone(self):
        calls = []
        home = self.dir / "cargo-home"
        src = home / "registry" / "src" / "index.crates.io-0000"
        for name, version in [("serde", "1.0.0"), ("winapi", "0.3.9"), ("skia-bindings", "0.1.0")]:
            (src / ("%s-%s" % (name, version)) / "src").mkdir(parents=True)
            (src / ("%s-%s" % (name, version)) / "Cargo.toml").write_text(
                '[package]\nname = "%s"\nlicense-file = "COPYING"\n\n[lib]\npath = "src/x.rs"\n' % name)

        def cargo(root, *args):
            calls.append(args)
            target = args[args.index("--target") + 1]
            lines = ["longshot-builder v0.1.0 (/checkout/builder)\tGPL-3.0-or-later\t", "serde v1.0.0\tMIT\thttps://s",
                     "serde v1.0.0\tMIT\thttps://s (*)"]
            return "\n".join(lines + (["winapi v0.3.9\tMIT OR Apache-2.0\t"] if "windows" in target else [])) + "\n"

        orig = rn.cargo
        self.addCleanup(setattr, rn, "cargo", orig)
        rn.cargo = cargo
        env = unittest.mock.patch.dict("os.environ", {"CARGO_HOME": str(home)})
        env.start()
        self.addCleanup(env.stop)
        got = rn.collect(str(ROOT))
        self.assertEqual([(p["name"], p["version"]) for p in got], [("serde", "1.0.0"), ("winapi", "0.3.9")],
                         "skia, in no root's tree, is not shipped; nor a path crate")
        serde = got[0]
        self.assertEqual((serde["license"], serde["repository"], serde["license_file"]), ("MIT", "https://s", "COPYING"))
        self.assertEqual(serde["lib"], str(src / "serde-1.0.0" / "src" / "x.rs"))
        self.assertIsNone(got[1]["repository"])
        # (cargo's tree alone, each root's for each platform: no workspace-wide metadata, nothing fetched for the rest)
        self.assertEqual([c[0] for c in calls], ["tree"] * (len(rn.ROOTS) * len(rn.TARGETS)))
        for c in calls:
            self.assertIn("normal,no-proc-macro", c)
            self.assertIn("--locked", c)

if __name__ == "__main__":
    unittest.main()
