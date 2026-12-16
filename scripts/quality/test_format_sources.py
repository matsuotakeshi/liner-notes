"""Contract checks for the format-only migration and the diagnostic baseline."""

import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch

import audit
from format_sources import check_equivalence, formatted, publish, targets


class FormatTests(unittest.TestCase):
    def setUp(self):
        self.sample = {
            "src/code.c": b"int  f(void){return 1;}\n",
            "src/part.inc": b"static  int var;\n",
            "src/header.h": b"void  run(void);\n",
            "src/display_guides.def": b"DISPLAY_GUIDE(TEST)\n",
            "tests/test.py": b"x=1\n",
            "tool": b"#!/usr/bin/env python3\nx=2\n",
            "resources/default/test.py": b"broken\n",
            "third_party/foreign.c": b"int   leave;\n",
            "src/locales/ja.def": b" leave  \n",
            "src/storage_normalized_fields.inc": b" leave  \n",
        }

    def test_explicit_scope_and_idempotence(self):
        original = self.sample.copy()
        groups = targets(self.sample)
        self.assertEqual(len(groups["c"]), 4)
        self.assertEqual(groups["python"], ["tests/test.py", "tool"])
        changes = formatted(self.sample)
        self.assertEqual(self.sample, original)
        self.assertEqual(
            set(changes), {"src/code.c", "src/part.inc", "src/header.h", "tests/test.py", "tool"}
        )
        self.assertEqual(formatted(original | changes), {})

    def test_equivalence(self):
        check_equivalence("ok.py", b"x=1;y=2\n", b"x = 1\ny = 2\n", "python")
        check_equivalence("ok.h", b"#define X 1\n", b"#define X \\\n 1\n", "c")
        for lang, old, new in (
            ("c", b'puts("a  b");', b'puts("a b");'),
            ("c", b"a + +b;", b"a++ b;"),
            ("c", b"b == 1", b"b = 1"),
            ("c", b"#define F(a) a", b"#define F (a) a"),
            ("c", b"#define X a\n+b", b"#define X a + b"),
            ("python", b"print(' ')", b"print('')"),
        ):
            with self.subTest(before=old), self.assertRaises(ValueError):
                check_equivalence("source", old, new, lang)

    def test_rejects_non_idempotent_formatter(self):
        def alternate(root, groups):
            with (root / "src/code.c").open("ab") as stream:
                stream.write(b" ")

        with patch("format_sources.apply_tools", side_effect=alternate):
            with self.assertRaisesRegex(ValueError, "Second formatting pass"):
                formatted(self.sample)

    def test_refuse_stale_input_before_first_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            (root / "first").write_bytes(b"1")
            (root / "second").write_bytes(b"edited")
            with self.assertRaises(ValueError):
                publish(root, {"first": b"1", "second": b"2"}, {"first": b"one", "second": b"two"})
            self.assertEqual((root / "first").read_bytes(), b"1")

    def test_choose_only_one_reference_per_file(self):
        old = {"a.c": b"if(x)return;", "b.py": b"x=1"}
        new = {"a.c": b"if (x)\n    return;", "b.py": b"x = 1"}
        marks = [(("b.py", "ruff-format", "", ""), 1)]
        chosen = audit.comparison_reference(old, new, marks)
        self.assertEqual(chosen, {"a.c": new["a.c"], "b.py": old["b.py"]})
        issue = ("a.c", 1, "C-block", "")
        before = audit.fingerprints(chosen, [issue])
        other = audit.fingerprints({"a.c": b"if (y)\n    return;"}, [issue])
        self.assertEqual(list(audit.additions(before, other)), [issue[:3]])
        self.assertEqual(list(audit.additions(before, before * 2)), [issue[:3]])


if __name__ == "__main__":
    unittest.main()
