"""Small positive and negative fixtures for the v0.79 baseline gate."""

from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import audit
from c_metrics import measure, new_parser
from formatting import measure_format
from scope import classify, inventory


class BaselineTests(unittest.TestCase):
    def test_scope(self):
        self.assertEqual(classify(Path("src/manual.inc"), b""), "fragment")
        self.assertEqual(classify(Path("src/display_guides.def"), b""), "definitions")
        self.assertEqual(classify(Path("src/storage_normalized_fields.inc"), b""), "generated")
        self.assertEqual(classify(Path("src/locales/en.def"), b""), "resource")
        self.assertEqual(classify(Path("webui/static/xterm.js"), b""), "vendor")
        self.assertEqual(classify(Path("webui/static/app.js"), b""), "javascript")
        self.assertEqual(classify(Path("rc.d/example"), b"#!/bin/sh"), "shell")
        with self.assertRaises(ValueError):
            classify(Path("src/unknown.rs"), b"")

    def test_missing_inputs(self):
        with patch("scope.subprocess.check_output", return_value=b""):
            with self.assertRaises(ValueError):
                inventory(Path.cwd())
        with tempfile.TemporaryDirectory() as tmp, self.assertRaises(ValueError):
            audit.collect({"Makefile": b"all:\n"}, Path(tmp))

    def test_tool_failures(self):
        for failure in (FileNotFoundError(), subprocess.CompletedProcess([], 2)):
            with self.subTest(failure=failure), patch("audit.subprocess.run") as run:
                if isinstance(failure, Exception):
                    run.side_effect = failure
                else:
                    run.return_value = failure
                with self.assertRaises((FileNotFoundError, RuntimeError)):
                    list(audit.python_warnings(Path.cwd(), ["example.py"]))

    def test_read_only_format_comparison(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bad = {"one.c": b"int  x;\n", "two.py": b"x=1\n"}
            for name, data in bad.items():
                (root / name).write_bytes(data)
            self.assertEqual(
                list(measure_format(root, audit.ROOT, ["one.c"], ["two.py"], [])),
                [("one.c", "clang-format"), ("two.py", "ruff-format")],
            )
            for name, data in bad.items():
                self.assertEqual((root / name).read_bytes(), data)
            (root / "one.c").write_bytes(b"int x;\n")
            (root / "two.py").write_bytes(b"x = 1\n")
            self.assertEqual(list(measure_format(root, audit.ROOT, ["one.c"], ["two.py"], [])), [])
            with patch(
                "formatting.subprocess.run",
                return_value=subprocess.CompletedProcess([], 1, "broken"),
            ):
                with self.assertRaises(RuntimeError):
                    list(measure_format(root, audit.ROOT, ["one.c"], ["two.py"], []))

    def test_real_ruff_warning(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            path = root / "example.py"
            path.write_bytes(b"print(unknown_name)\n")
            results = list(audit.python_warnings(root, [path.name]))
            self.assertEqual([entry[:3] for entry in results], [("example.py", 1, "F821")])
            path.write_bytes(b"print(42)\n")
            self.assertEqual(list(audit.python_warnings(root, [path.name])), [])

    def test_same_count_different_violation(self):
        warning = ("x.c", 1, "C-block", "")
        first = audit.fingerprints({"x.c": b"if (x) return;"}, [warning])
        other = audit.fingerprints({"x.c": b"if (y) return;"}, [warning])
        self.assertEqual(list(audit.additions(first, other)), [("x.c", 1, "C-block")])
        self.assertEqual(list(audit.additions(first, first + first)), [("x.c", 1, "C-block")])
        self.assertEqual(list(audit.additions(first, first)), [])

    def test_measurements(self):
        source = b"""int f(int x)
{
    if (x) { return 1; }
    else if (x + 1) { while (x) { x--; } }
    return 0;
}
"""
        functions, _, warnings = measure(new_parser(), source, False)
        self.assertEqual(functions, [("f", 2, 5, 2)])
        self.assertEqual(warnings, [])
        damaged = source.replace(b"{ return 1; }", b"return 1;")
        self.assertEqual(measure(new_parser(), damaged, False)[2], [("C-block", 3)])
        self.assertTrue(measure(new_parser(), b"int bad( {", False)[2])

    def test_pointer_returns_and_function_pointer_data(self):
        source = b"const char *title(void);\nvoid (*hook)(int);\ntypedef int Count;\n"
        _, docs, _ = measure(new_parser(), source, True)
        self.assertEqual(docs, [("prototype", 1, "title"), ("typedef", 3, "Count")])


if __name__ == "__main__":
    unittest.main()
