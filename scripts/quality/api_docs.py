"""Check the member journal API contract against C declarations and generated documentation."""

import argparse
from dataclasses import dataclass
from html.parser import HTMLParser
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET

import c_metrics

ROOT = Path(__file__).resolve().parents[2]
# Keep this inventory independent of Doxygen. A removed INPUT entry must
# not silently shrink the contract. Check members.h before member_snapshot.c.
SOURCES = (
    "members.h",
    "member_journal.h",
    "member_index.h",
    "member_snapshot.c",
    "member_startup.h",
    "registration_policy.h",
    "member_login.h",
    "member_id_format.h",
    "member_frame.h",
    "member_removal.h",
    "member_display_name.h",
    "member_record.h",
    "member_fields.h",
    "member_settings_repository.h",
    "member_core_internal.h",
    "member_keys.h",
    "application_repository.h",
    "group_epoch_internal.h",
)
# Build these separately. They must not change the member API archive.
EXTRA_HEADERS = (
    "storage_sqlite.h",
    "journal_io.h",
    "journal_lock.h",
    "record_bytes.h",
    "journal_retention.h",
    "journal_text.h",
    "journal_number.h",
    "durable.h",
    "display_template.h",
    "terminal_pager.h",
    "batch_core.h",
    "batch_protocol.h",
    "list_navigation_core.h",
    "list_navigation_protocol.h",
    "mail_navigation_core.h",
    "traversal_core.h",
    "traversal_protocol.h",
    "mmm_scan_cursor.h",
    "connection_core.h",
    "connection_protocol.h",
    "connection_labels.h",
    "binary_v1.h",
    "connector_core.h",
    "transfer_protocol.h",
    "download_protocol.h",
    "download_core.h",
    "mail_core.h",
    "chat_core.h",
    "chat.h",
    "editor_core.h",
    "session_core.h",
    "session_ui.h",
    "session.h",
    "doors.h",
    "door_core.h",
    "door_config.h",
    "door_protocol.h",
    "catalog.h",
    "catalog_update_scope.h",
    "moderation.h",
    "extras.h",
    "catalog_core.h",
    "catalog_policy_core.h",
    "authentication_core.h",
    "authentication_form.h",
    "authentication_repository.h",
    "link_core.h",
    "link_repository.h",
    "notification_core.h",
    "conference_core.h",
    "vault_query_core.h",
    "vault_management_core.h",
    "preference_core.h",
    "session_policy_core.h",
    "board_topology_core.h",
    "catalog_group_core.h",
    "board_topology_repository.h",
    "catalog_group_repository.h",
    "form_flow_core.h",
    "message_flow_core.h",
    "activity_core.h",
    "activity_repository.h",
    "member_core.h",
    "article_core.h",
    "article_repository.h",
    "board_policy.h",
    "board_policy_repository.h",
    "ssh_transport.h",
    "terminal.h",
    "terminal_charset.h",
    "telnet.h",
    "connector_protocol.h",
    "preference_protocol.h",
    "chat_preference_protocol.h",
    "download_repository.h",
    "mail_repository.h",
    "runtime_queue.h",
    "runtime_completion.h",
    "runtime_effects.h",
    "runtime_services.h",
    "runtime_report.h",
    "runtime_transfer.h",
    "runtime_zmodem.h",
    "runtime_io.h",
    "runtime_stream.h",
    "runtime_channel.h",
    "runtime_interactive.h",
    "runtime_door.h",
    "runtime_peers.h",
    "runtime_lifecycle.h",
    "runtime_watch.h",
    "runtime_deadlines.h",
    "runtime_socket.h",
    "runtime_poll.h",
    "zmodem_host.h",
    "transfer_mode.h",
    "transfer_line.h",
    "transfer_payload.h",
    "session_io.h",
    "runtime_records.h",
    "runtime_userlog.h",
    "userlog_read.h",
    "userlog.h",
    "runtime_display.h",
    "runtime_options.h",
    "runtime_presentation.h",
    "runtime_site.h",
    "runtime_limits.h",
    "runtime_limit_config.h",
    "board.h",
    "board_request.h",
    "board_article_pages.h",
    "board_member_pages.h",
    "board_mail_pages.h",
    "board_worker.h",
    "worker_thread.h",
    "board_store.h",
    "board_journal.h",
    "board_record.h",
    "board_index.h",
    "board_thread.h",
    "board_branch.h",
    "db_index.h",
    "board_access.h",
    "board_moves.h",
    "mail_files.h",
    "vault_bridge.h",
    "vault_descriptor.h",
    "vault_payload.h",
    "vault_staging.h",
    "vault_paths.h",
    "vault_files.h",
    "vault_disk_usage.h",
    "vault_access.h",
    "vault_index.h",
    "vault.h",
    "board_feature_store.h",
    "board_subscriptions.h",
    "board_traversal.h",
    "profile_store.h",
    "transfer.h",
    "upload_status.h",
    "mailbox.h",
    "mail_attachments.h",
    "session_transfer_input.h",
    "session_transfer_keys.h",
    "board_dispatch.h",
    "board_features.h",
    "board_conference.h",
    "vault_worker.h",
    "vault_worker_session.h",
    "download.h",
    "download_line.h",
    "download_report.h",
    "vault_policy.h",
    "vault_record.h",
)
COMPACTION = {
    "members_compact",
    "snapshot_account",
    "snapshot_member_state",
    "member_journal_write_row",
}


def has_text(element):
    return element is not None and bool("".join(element.itertext()).strip())


def documented_labels(group, name, kind):
    """Validate each Doxygen item before combining parameter or return labels."""
    items = group.findall("parameteritem")
    if not items:
        raise ValueError(f"{name}: empty {kind} list")
    names = []
    for item in items:
        labels = item.findall("parameternamelist/parametername")
        if not labels or not all(map(has_text, labels)):
            if kind == "parameter":
                raise ValueError(f"{name}: expected named parameters")
            raise ValueError(f"{name}: unnamed {kind}")
        descriptions = item.findall("parameterdescription")
        if not descriptions or not all(map(has_text, descriptions)):
            raise ValueError(f"{name}: missing {kind} description")
        names.extend("".join(label.itertext()) for label in labels)
    return names


def declared_type(node, name, kind):
    """A type may consist entirely of a nested Doxygen reference."""
    element = node.find("type")
    if not has_text(element):
        raise ValueError(f"{name}: missing {kind} type")
    return "".join(element.itertext()).strip()


def check_parameters(function, name, source_names):
    """Match the declared names to documented inputs and outputs, preserving duplicates."""
    declarations = function.findall("param")
    parameters = []
    for param in declarations:
        kind = declared_type(param, name, "parameter")
        # Only a lone unnamed void marks an empty C parameter list.
        if len(declarations) == 1 and kind == "void" and param.find("declname") is None:
            continue
        parameters.append(param.findtext("declname"))
    if source_names is not None and tuple(parameters) != source_names:
        raise ValueError(f"{name}: C parameters {source_names}, XML parameters {parameters}")
    documented = []
    for group in function.findall(".//parameterlist[@kind='param']"):
        documented.extend(documented_labels(group, name, "parameter"))
    if not all(parameters) or not all(documented) or sorted(parameters) != sorted(documented):
        raise ValueError(f"{name}: expected parameters {parameters}, documented {documented}")


def check_returns(function, name, signature):
    """Accept a return section or individual return codes for a non-void function."""
    is_void = declared_type(function, name, "return") == "void"
    if signature is not None and is_void != signature.is_void:
        raise ValueError(f"{name}: XML disagrees with C return contract")
    if is_void:
        return
    returns = function.findall(".//simplesect[@kind='return']")
    codes = function.findall(".//parameterlist[@kind='retval']")
    if not (returns or codes) or not all(map(has_text, returns)):
        raise ValueError(f"{name}: missing return value")
    seen = set()
    for group in codes:
        for code in documented_labels(group, name, "return value"):
            label = code.strip()
            if label in seen:
                raise ValueError(f"{name}: duplicate return value {label}")
            seen.add(label)


def check_function(function, signature=None):
    """Check documented parameter names, descriptions and return contracts in the XML."""
    name = function.findtext("name")
    if not has_text(function.find("briefdescription")):
        raise ValueError(f"{name}: missing brief")
    check_parameters(function, name, signature.parameters if signature else None)
    check_returns(function, name, signature)


def parameter_names(symbol):
    """Read only the outer declaration, including names of callbacks and arrays."""
    name = c_metrics.declared_name(symbol)
    arguments = symbol.parent.child_by_field_name("parameters")
    params = [p for p in arguments.named_children if p.type != "comment"]
    if len(params) == 1 and params[0].text == b"void":
        return ()
    names = tuple(c_metrics.declared_name(p) for p in params)
    if "<unresolved>" in names:
        raise ValueError(f"{name}: unnamed or unsupported C parameter")
    return names


@dataclass(frozen=True)
class Signature:
    """Parts of the C declaration that determine required documentation."""

    parameters: tuple[str, ...]
    is_void: bool


def declares_void(symbol):
    """Only a direct void return has no value. A pointer to void is a value."""
    outer = symbol.parent.parent
    if outer.type == "pointer_declarator":
        return False
    result = outer.child_by_field_name("type")
    if result is None:
        raise ValueError(f"{c_metrics.declared_name(symbol)}: missing C return type")
    return result.text == b"void"


def declared_signatures(parser, path):
    """Index prototypes and definitions by name without selecting a platform branch."""
    root, nodes = c_metrics.parse_symbols(parser, path.read_bytes())
    if root.has_error or nodes.get("parse_error"):
        raise ValueError(f"{path}: cannot establish the declaration inventory")
    symbols = []
    if path.suffix == ".h":
        symbols.extend(c_metrics.header_prototypes(nodes))
    for definition in nodes.get("function", []):
        symbol = c_metrics.prototype_identifier(definition.child_by_field_name("declarator"))
        if symbol is None:
            raise ValueError(f"{path}: cannot establish the declaration inventory")
        symbols.append(symbol)

    signatures = {}
    for symbol in symbols:
        name = c_metrics.declared_name(symbol)
        current = Signature(parameter_names(symbol), declares_void(symbol))
        previous = signatures.setdefault(name, current)
        if current.parameters != previous.parameters:
            raise ValueError(f"{name}: conflicting C parameter lists in {path}")
        if current.is_void != previous.is_void:
            raise ValueError(f"{name}: conflicting C return contracts in {path}")
    return signatures


def check_links(sections, targets):
    """The journal's @see entries link to documented functions in this set."""
    for section in sections:
        links = section.findall(".//ref")
        if not links or any(link.get("refid") not in targets for link in links):
            raise ValueError(f"unresolved API reference: {''.join(section.itertext()).strip()}")


class PageTargets(HTMLParser):
    """Collect real fragment destinations, ignoring links and text mentioning an ID."""

    def __init__(self):
        super().__init__()
        self.targets = set()

    def handle_starttag(self, tag, attrs):
        for key, value in attrs:
            if value and (key == "id" or (tag == "a" and key == "name")):
                self.targets.add(value)


def check_html_targets(page, refid, functions):
    """Doxygen combines the page and fragment as <page>_1<anchor> in XML."""
    parser = PageTargets()
    parser.feed(page.read_text(encoding="utf-8"))
    parser.close()
    prefix = refid + "_1"
    for function in functions:
        identifier = function.get("id", "")
        if not identifier.startswith(prefix) or identifier[len(prefix) :] not in parser.targets:
            raise ValueError(f"{refid}: missing HTML target for {function.findtext('name')}")


def check_file(output, refid, signatures, targets, *, optional=()):
    """Require the generated file page as well as the functions it should document."""
    page = output / "html" / f"{refid}.html"
    if not page.is_file():
        raise ValueError(f"{refid}: missing HTML page")
    document = ET.parse(output / "xml" / f"{refid}.xml")
    functions = document.findall(".//memberdef[@kind='function']")
    required = set(signatures).difference(optional)
    missing = required - {function.findtext("name") for function in functions}
    if missing:
        raise ValueError(f"{refid}: missing functions {sorted(missing)}")
    check_links(document.findall(".//simplesect[@kind='see']"), targets)
    for function in functions:
        name = function.findtext("name")
        if name not in signatures:
            raise ValueError(f"{refid}: unexpected function in file XML: {name}")
        check_function(function, signatures[name])
    check_html_targets(page, refid, functions)
    return functions


def direct_callees(graph, caller):
    """Resolve Graphviz node IDs within this SVG, joining labels split across lines."""
    labels = {
        group.findtext("{*}title"): "".join(node.text or "" for node in group.findall(".//{*}text"))
        for group in graph.findall(".//{*}g[@class='node']")
    }
    children = set()
    for edge in graph.findall(".//{*}g[@class='edge']"):
        source, _, target = edge.findtext("{*}title", "").partition("->")
        if labels.get(source) == caller and target in labels:
            children.add(labels[target])
    return children


def check_graph(html):
    """Require all direct compaction calls in the same generated diagram."""
    caller = "members_compact"
    required = COMPACTION - {caller}
    for path in html.glob("*_cgraph.svg"):
        if required <= direct_callees(ET.parse(path), caller):
            return
    raise ValueError("missing compaction SVG call graph")


def documentation_files(config, index, sources=SOURCES):
    """Match effective INPUT paths and unique generated pages to the reviewed sources."""
    paths = [node.text or "" for node in config.findall(".//option[@id='INPUT']/value")]
    if sorted(paths) != sorted(f"src/{name}" for name in sources):
        raise ValueError(f"Doxygen INPUT differs from the reviewed API inventory: {paths}")

    files = {}
    for item in index.findall("compound[@kind='file']"):
        name = item.findtext("name")
        refid = item.get("refid", "")
        if name not in sources or name in files:
            raise ValueError(f"unexpected or duplicate API file: {name}")
        if not re.fullmatch(r"[A-Za-z0-9_-]+", refid) or refid in files.values():
            raise ValueError(f"{name}: invalid or duplicate page identifier: {refid}")
        files[name] = refid
    missing = set(sources) - files.keys()
    if missing:
        raise ValueError(f"missing from documentation: {sorted(missing)}")
    return files


def function_names(nodes, attribute, page):
    """Key names by Doxygen identifier, not by spelling shared across files."""
    names = {}
    for node in nodes:
        identifier = node.get(attribute)
        name = node.findtext("name")
        if not identifier or not name or identifier in names:
            raise ValueError(f"{page}: invalid or duplicate function entry: {identifier}")
        names[identifier] = name
    return names


def function_index(index):
    """Only file entries checked against the generated XML can satisfy @see links."""
    pages = {}
    targets = set()
    for item in index.findall("compound[@kind='file']"):
        page = item.attrib["refid"]
        names = function_names(item.findall("member[@kind='function']"), "refid", page)
        if targets.intersection(names):
            raise ValueError(f"{page}: duplicate function identifier across files")
        targets.update(names)
        pages[page] = names
    return pages, targets


def check_function_index(page, functions, expected):
    actual = function_names(functions, "id", page)
    if actual != expected:
        changed = sorted(set(actual.items()) ^ set(expected.items()))
        raise ValueError(f"{page}: function index differs from file XML: {changed}")


def check_declared_names(page, index_entries, expected):
    """A generated page can only describe functions present in its C source."""
    seen = set()
    for name in index_entries.values():
        if name not in expected or name in seen:
            raise ValueError(f"{page}: unexpected or duplicate function: {name}")
        seen.add(name)


def verify_pages(output, sources):
    index = ET.parse(output / "xml" / "index.xml")
    files = documentation_files(ET.parse(output / "xml" / "Doxyfile.xml"), index, sources)
    pages, targets = function_index(index)
    parser = c_metrics.new_parser()
    symbols = {}
    for name in sources:
        signatures = declared_signatures(parser, ROOT / "src" / name)
        # Doxygen may coalesce the definition with its documented public declaration.
        optional = ()
        if name == "member_snapshot.c" and "members_compact" in symbols:
            if signatures.get("members_compact") != symbols["members_compact"]:
                raise ValueError("members_compact: expected definition matching the header")
            optional = ("members_compact",)
        page = files[name]
        check_declared_names(page, pages[page], signatures)
        functions = check_file(output, page, signatures, targets, optional=optional)
        check_function_index(page, functions, pages[page])
        symbols.update(signatures)
    return len(symbols)


def verify(output):
    count = verify_pages(output, SOURCES)
    check_graph(output / "html")
    print(
        f"Member journal API: {count} functions, {len(SOURCES)} files, "
        "HTML, XML and compaction graph verified"
    )


def build(config, output):
    subprocess.run(
        ["doxygen", "-"],
        input=config + f"\nOUTPUT_DIRECTORY = {output.relative_to(ROOT).as_posix()}\n",
        encoding="utf-8",
        check=True,
        cwd=ROOT,
        timeout=120,
    )


def check_extra_headers(config, output):
    inputs = " ".join(f"src/{name}" for name in EXTRA_HEADERS)
    build(config + f"\nINPUT = {inputs}\n", output)
    count = verify_pages(output, EXTRA_HEADERS)
    print(f"Additional API: {count} functions, {len(EXTRA_HEADERS)} headers, HTML and XML verified")


def main(*, extra_headers=False):
    """Build from scratch so a stale graph or XML file cannot satisfy the checks."""
    artifacts = ROOT / "build" / "quality"
    artifacts.mkdir(parents=True, exist_ok=True)
    config = (ROOT / "Doxyfile").read_text(encoding="utf-8")
    with TemporaryDirectory(dir=artifacts.parent) as scratch:
        output = Path(scratch) / "api"
        build(config, output)
        verify(output)
        if extra_headers:
            check_extra_headers(config, Path(scratch) / "extra")
        archive = shutil.make_archive(str(Path(scratch) / "member-api"), "zip", output)
        Path(archive).replace(artifacts / "member-api.zip")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--extra-headers",
        action="store_true",
        help="also verify the additional public headers listed in EXTRA_HEADERS outside the archive",
    )
    main(extra_headers=parser.parse_args().extra_headers)
