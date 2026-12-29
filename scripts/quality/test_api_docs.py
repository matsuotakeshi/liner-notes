"""Boundary fixtures for generated member API documentation."""

from pathlib import Path
import tempfile
import unittest
import xml.etree.ElementTree as ET

import api_docs
from scope import classify

CONTRACT = """
<memberdef kind="function"><name>write_row</name><type>int</type>
<param><type>int</type><declname>fd</declname></param>
<briefdescription><para>Write one record.</para></briefdescription>
<detaileddescription>
<parameterlist kind="param"><parameteritem>
<parameternamelist><parametername>fd</parametername></parameternamelist>
<parameterdescription>Borrowed descriptor.</parameterdescription>
</parameteritem></parameterlist>
<simplesect kind="return">Whether the write succeeded.</simplesect>
</detaileddescription></memberdef>"""


class DocumentationTests(unittest.TestCase):
    def test_exact_configuration_path(self):
        self.assertEqual(classify(Path("Doxyfile"), b""), "data")
        with self.assertRaises(ValueError):
            classify(Path("unreviewed/Doxyfile"), b"")

    def test_contract(self):
        api_docs.check_function(ET.fromstring(CONTRACT))
        for text in ("Write one record.", "Borrowed descriptor.", "Whether the write succeeded."):
            with self.subTest(text=text), self.assertRaises(ValueError):
                api_docs.check_function(ET.fromstring(CONTRACT.replace(text, "")))

    def test_parameter_names(self):
        for value in ("output", "", "fd</parametername><parametername>fd"):
            with self.subTest(name=value), self.assertRaisesRegex(ValueError, "parameters"):
                api_docs.check_function(
                    ET.fromstring(
                        CONTRACT.replace(">fd</parametername>", f">{value}</parametername>")
                    )
                )

    def test_disappearing_prototype(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "html").mkdir()
            (root / "xml").mkdir()
            (root / "xml/api.xml").write_text(f"<root>{CONTRACT}</root>", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "HTML"):
                api_docs.check_file(root, "api", {"write_row"}, set())
            (root / "html/api.html").write_text("<html></html>", encoding="utf-8")
            api_docs.check_file(root, "api", {"write_row"}, set())
            header = root / "api.h"
            header.write_text("int write_row(int fd);\nvoid close_file(void);\n", encoding="utf-8")
            names = api_docs.expected_functions(api_docs.c_metrics.new_parser(), header)
            with self.assertRaisesRegex(ValueError, "close_file"):
                api_docs.check_file(root, "api", names, set())

    def test_links_must_resolve(self):
        section = ET.fromstring('<simplesect kind="see"><para>close_file</para></simplesect>')
        with self.assertRaisesRegex(ValueError, "reference"):
            api_docs.check_links([section], {"target"})
        ET.SubElement(section.find("para"), "ref", refid="target").text = "close_file"
        with self.assertRaisesRegex(ValueError, "reference"):
            api_docs.check_links([section], {"other"})
        api_docs.check_links([section], {"target"})

    def test_graph_needs_compaction_path_in_one_diagram(self):
        with tempfile.TemporaryDirectory() as directory:
            html = Path(directory)
            with self.assertRaisesRegex(ValueError, "graph"):
                api_docs.check_graph(html)
            nodes = "".join(
                f'<g class="node"><title>{name}</title><text>{name}</text></g>'
                for name in sorted(api_docs.COMPACTION)
            )
            edges = [
                f'<g class="edge"><title>members_compact-&gt;{name}</title></g>'
                for name in sorted(api_docs.COMPACTION - {"members_compact"})
            ]
            for index, subset in enumerate(([], edges[:1], edges[1:], edges)):
                (html / f"{index}_cgraph.svg").write_text(
                    f'<svg xmlns="http://www.w3.org/2000/svg">{nodes}{"".join(subset)}</svg>',
                    encoding="utf-8",
                )
                if index < 3:
                    with self.assertRaisesRegex(ValueError, "graph"):
                        api_docs.check_graph(html)
            api_docs.check_graph(html)


if __name__ == "__main__":
    unittest.main()
