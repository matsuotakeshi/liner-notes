"""Contract checks for the format-only migration and the diagnostic baseline."""

import subprocess
import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch

import audit
from check_boundaries import reformat_copy
from formatting import source_batches
from format_sources import apply_tools, check_equivalence, formatted, publish, targets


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

    def assert_batches(self, run, separator, expected, *, cwd=None):
        batches = []
        for call in run.call_args_list:
            self.assertTrue(call.kwargs["check"])
            self.assertEqual(call.kwargs.get("cwd"), cwd)
            command = call.args[0]
            batches.append(command[command.index(separator) + 1 :])
        self.assertEqual(batches, expected)

    def test_invalid_batch_size_cannot_skip_inputs(self):
        for limit in (0, -1):
            with self.subTest(limit=limit), self.assertRaises(ValueError):
                list(source_batches(["file.c"], limit=limit))

    def test_format_batches_keep_languages_separate_and_stop_on_error(self):
        c = [f"src/file {i}.c" for i in range(51)]
        python = [f"-file{i}.py" for i in range(50)]
        groups = {"c": c, "python": python}
        with tempfile.TemporaryDirectory() as tmp, patch("format_sources.subprocess.run") as run:
            root = Path(tmp)
            apply_tools(root, groups)
            self.assert_batches(run, "--", [c[:50], c[50:], python], cwd=root)

            run.reset_mock()
            run.side_effect = [None, subprocess.CalledProcessError(1, "clang-format")]
            with self.assertRaises(subprocess.CalledProcessError):
                apply_tools(root, groups)
            self.assertEqual(run.call_count, 2)

    def test_boundary_copy_formats_sorted_groups_before_editing_makefile(self):
        with tempfile.TemporaryDirectory() as tmp, patch("check_boundaries.subprocess.run") as run:
            root = Path(tmp)
            (root / "src").mkdir()
            paths = [root / "src" / f"{i:02d}.h" for i in range(41)]
            for path in reversed(paths):
                path.touch()
            makefile = root / "Makefile"
            original = b"SESSION_SOURCES= example.c\n"
            makefile.write_bytes(original)
            run.side_effect = [None, subprocess.CalledProcessError(1, "clang-format")]
            with self.assertRaises(subprocess.CalledProcessError):
                reformat_copy(root)
            self.assertEqual(makefile.read_bytes(), original)
            self.assert_batches(run, "-i", [paths[:40], paths[40:]])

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

    def test_stable_output_still_requires_equivalence_for_each_language(self):
        original = self.sample.copy()
        for name, data, diagnostic in (
            ("src/header.h", b"int run(void);\n", "C tokens changed"),
            ("tests/test.py", b"x = 2\n", "Python syntax tree changed"),
        ):
            roots = []

            def change_copy(root, groups):
                roots.append(root)
                (root / "src/code.c").write_bytes(b"int f(void) { return 1; }\n")
                (root / name).write_bytes(data)

            with (
                self.subTest(path=name),
                patch("format_sources.apply_tools", side_effect=change_copy),
            ):
                with self.assertRaisesRegex(ValueError, f"{diagnostic}: {name}"):
                    formatted(self.sample)
                self.assertEqual(self.sample, original)
                self.assertEqual(len(roots), 2)
                self.assertEqual(roots[0], roots[1])
                self.assertFalse(roots[0].exists())

    def test_second_pass_also_checks_files_unchanged_by_first_pass(self):
        def edit_last(root, groups):
            if apply.call_count == 2:
                (root / "tool").write_bytes(b"#!/usr/bin/env python3\nx = 2\n")

        with patch("format_sources.apply_tools", side_effect=edit_last) as apply:
            with self.assertRaisesRegex(ValueError, "Second formatting pass changed tool"):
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
