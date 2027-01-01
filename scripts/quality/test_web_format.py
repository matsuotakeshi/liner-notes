"""Exercise the real formatter and verify fail-closed inventory and publication rules."""

import json
from pathlib import Path
import subprocess
import unittest
from unittest.mock import patch

from format_sources import ROOT, inventory, web_changes


class WebFormatTests(unittest.TestCase):
    def setUp(self):
        self.files = {
            "script.js": b"const n=1;",
            "test.cjs": b"module.exports=1;",
            "docs/a.css": b"body{color:red}",
            "page.html": b"<body><p>hi</p></body>",
            "webui/static/xterm.js": b"\xff",
            "evidence/fixture.js": b"never execute",
            "resources/ui/menu.html": b"\xfe",
        }

    def test_real_pass(self):
        changes = web_changes(self.files)
        self.assertEqual(set(changes), {"script.js", "test.cjs", "docs/a.css", "page.html"})
        self.assertEqual(web_changes(self.files | changes), {})

    def test_require_complete_output_and_success(self):
        with self.assertRaisesRegex(ValueError, "Missing Web"):
            web_changes({"script.js": b"const n=1;"})
        with patch("format_sources.subprocess.run") as run:
            run.return_value.stdout = json.dumps({"script.js": "x"}).encode()
            with self.assertRaisesRegex(ValueError, "Incomplete Web"):
                web_changes(self.files)
            run.side_effect = subprocess.CalledProcessError(1, "node")
            with self.assertRaises(subprocess.CalledProcessError):
                web_changes(self.files)
            self.assertTrue(run.call_args.kwargs["check"])

    def test_validate_inputs_before_launch(self):
        with patch("format_sources.subprocess.run") as run:
            for name in ("docs/a.css", "page.html"):
                without = {k: v for k, v in self.files.items() if k != name}
                with self.subTest(missing=name), self.assertRaisesRegex(ValueError, "Missing Web"):
                    web_changes(without)
            with self.assertRaises(UnicodeDecodeError):
                web_changes(self.files | {"page.html": b"\xff"})
            run.assert_not_called()

    def test_match_by_path_and_return_only_changed_utf8_bytes(self):
        inputs = self.web_inputs()
        page = "<p>\u65e5\u672c\u8a9e</p>"
        outputs = dict(reversed(list(inputs.items()))) | {"page.html": page}
        with patch("format_sources.subprocess.run") as run:
            run.return_value.stdout = json.dumps(outputs).encode("utf-8")
            self.assertEqual(web_changes(self.files), {"page.html": page.encode("utf-8")})
            self.assertEqual(json.loads(run.call_args.kwargs["input"]), inputs)

    def web_inputs(self):
        names = ("script.js", "test.cjs", "docs/a.css", "page.html")
        return {name: self.files[name].decode("utf-8") for name in names}

    def test_reject_replaced_paths_and_unusable_results(self):
        inputs = self.web_inputs()
        extra = inputs | {"evidence/fixture.js": "unexpected"}
        replaced = {k: v for k, v in extra.items() if k != "test.cjs"}
        with patch("format_sources.subprocess.run") as run:
            for result in (extra, replaced, list(inputs)):
                run.return_value.stdout = json.dumps(result).encode("utf-8")
                with self.subTest(result=result), self.assertRaisesRegex(ValueError, "Incomplete"):
                    web_changes(self.files)
            for bad in ("", " \r\n", None, 42):
                run.return_value.stdout = json.dumps(inputs | {"page.html": bad}).encode("utf-8")
                with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, "Empty Web"):
                    web_changes(self.files)
            for data, error in ((b"\xff", UnicodeDecodeError), (b"{", json.JSONDecodeError)):
                run.return_value.stdout = data
                with self.subTest(data=data), self.assertRaises(error):
                    web_changes(self.files)

    def test_tracked_web_sources(self):
        files = inventory(ROOT)
        changes = web_changes(files)
        self.assertEqual(web_changes(files | changes), {})
        print(f"Prettier dry run: {len(changes)} changed, zero on second pass")
        self.assertFalse(any(Path(name).name.startswith("xterm") for name in changes))


if __name__ == "__main__":
    unittest.main()
