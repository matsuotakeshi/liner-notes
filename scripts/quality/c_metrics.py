"""Measure C source trees without evaluating macros or compiling test programs."""

from tree_sitter import Language, Parser, Query, QueryCursor
import tree_sitter_c

C = Language(tree_sitter_c.language())
SYMBOLS = Query(
    C,
    """
    (function_definition) @function
    (declaration) @declaration
    (type_definition declarator: (_) @typedef)
    (preproc_def name: (identifier) @macro)
    (preproc_function_def name: (identifier) @macro)
    (enumerator name: (identifier) @enum_value)
    (struct_specifier name: (type_identifier) @struct body: (field_declaration_list))
    (enum_specifier name: (type_identifier) @enum body: (enumerator_list))
    (ERROR) @parse_error
""",
)
CONTROL_FIELDS = {
    "if_statement": "consequence",
    "for_statement": "body",
    "while_statement": "body",
    "do_statement": "body",
    "switch_statement": "body",
}


def control_metrics(body):
    """Measure control depth and record missing blocks, counting else-if as one level."""
    pending = [(body, 0)]
    maximum = 0
    missing = []
    while pending:
        node, depth = pending.pop()
        children = node.named_children
        field = CONTROL_FIELDS.get(node.type)
        arm = None
        if field:
            depth += 1
            maximum = max(maximum, depth)
            arm = node.child_by_field_name(field)
        elif node.type == "else_clause":
            arm = next((child for child in children if child.type != "comment"), None)
            if arm and arm.type == "if_statement":
                # The following if will count this level and check its own body.
                depth -= 1
                arm = None
        if arm and arm.type != "compound_statement":
            missing.append(node.start_point.row + 1)
        pending.extend((child, depth) for child in children)
    return maximum, missing


def declared_name(node):
    while node and node.type not in {"identifier", "type_identifier"}:
        if node.type == "parenthesized_declarator" and node.named_children:
            node = node.named_children[0]
        else:
            node = node.child_by_field_name("declarator")
    return node.text.decode("utf-8") if node else "<unresolved>"


def prototype_identifier(item):
    """Unwrap pointer returns, but exclude data such as void (*hook)(int)."""
    while item and item.type == "pointer_declarator":
        item = item.child_by_field_name("declarator")
    if not item or item.type != "function_declarator":
        return None
    symbol = item.child_by_field_name("declarator")
    return symbol if symbol and symbol.type == "identifier" else None


def header_prototypes(nodes):
    """Yield the identifier node for every header function, excluding callback data."""
    for decl in nodes.get("declaration", []):
        for item in decl.children_by_field_name("declarator"):
            symbol = prototype_identifier(item)
            if symbol:
                yield symbol


def header_symbols(nodes):
    for kind in ("typedef", "macro", "enum_value", "struct", "enum"):
        for node in nodes.get(kind, []):
            yield kind, node.start_point.row + 1, declared_name(node)
    for symbol in header_prototypes(nodes):
        yield "prototype", symbol.start_point.row + 1, declared_name(symbol)


def parse_symbols(parser, source):
    """Share the unexpanded C tree and symbol query with API verification."""
    root = parser.parse(source).root_node
    return root, QueryCursor(SYMBOLS).captures(root)


def measure(parser, source, header):
    root, nodes = parse_symbols(parser, source)
    functions = []
    warnings = []
    for node in sorted(nodes.get("function", []), key=lambda n: n.start_byte):
        body = node.child_by_field_name("body")
        if body is None:
            raise ValueError("Function has no body")
        line = body.start_point.row + 1
        size = body.end_point.row + 2 - line
        depth, missing = control_metrics(body)
        functions.append((declared_name(node), line, size, depth))
        warnings.extend(("C-block", number) for number in missing)
    errors = sorted(n.start_point.row + 1 for n in nodes.get("parse_error", []))
    warnings.extend(("C-parse", number) for number in errors)
    if root.has_error and not errors:
        warnings.append(("C-incomplete", 1))
    declarations = sorted(header_symbols(nodes)) if header else []
    return functions, declarations, warnings


def new_parser():
    return Parser(C)
