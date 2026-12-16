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

    def test_tracked_web_sources(self):
        files = inventory(ROOT)
        changes = web_changes(files)
        self.assertEqual(web_changes(files | changes), {})
        print(f"Prettier dry run: {len(changes)} changed, zero on second pass")
        self.assertFalse(any(Path(name).name.startswith("xterm") for name in changes))


if __name__ == "__main__":
    unittest.main()
