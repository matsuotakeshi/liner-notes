#!/usr/bin/env python3
"""Check the book, source coverage, redirects and every local URL/fragment."""

from pathlib import Path
import argparse
import json
import re
import sys
from html.parser import HTMLParser
from urllib.parse import unquote, urlsplit
from build import ROOT, DOC, convert, sha


class Page(HTMLParser):
    def __init__(self, s):
        super().__init__(convert_charrefs=True)
        self.ids = set()
        self.duplicates = []
        self.links = []
        self.feed(s)

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if a.get('id'):
            if a['id'] in self.ids:
                self.duplicates.append(a['id'])
            self.ids.add(a['id'])
        for key in ('href', 'src'):
            if a.get(key):
                self.links.append(a[key])


def _capture_inventory(doc, fail):
    active = {}
    # Previous editions may describe different images with the same filenames.
    groups = [doc] + [group for name, group in doc.items() if name.endswith('_capture')]
    for group in groups:
        # Some historical screenshots have only a known publication commit.
        commit = group.get('source_commit', group.get('published_commit', ''))
        if (
            not isinstance(commit, str)
            or not re.fullmatch('[0-9a-f]{40}', commit)
            or not group.get('method')
        ):
            fail('Missing screenshot origin or capture method')
        for name, digest in group['images'].items():
            if name in active:
                fail('Duplicate screenshot origin: ' + name)
            active[name] = digest
    if not active:
        fail('Empty screenshot inventory')
    return active


def _check_capture_files(folder, active, fail):
    actual = {path.name for path in folder.glob('ui-*.png')}
    for name in sorted(actual ^ active.keys()):
        fail('Screenshot inventory mismatch: ' + name)
    for name in sorted(actual & active.keys()):
        if sha(folder / name) != active[name]:
            fail('Screenshot digest mismatch: ' + name)


def check_captures(source, bundle, references, fail):
    """Match the current manual's actual screenshots to their recorded origins."""
    manifest = 'ui-capture-provenance.json'
    if (
        not (source / manifest).is_file()
        or not (bundle / manifest).is_file()
        or sha(source / manifest) != sha(bundle / manifest)
    ):
        fail('Missing or stale capture inventory in bundle')
        return
    doc = json.loads((source / manifest).read_bytes())
    active = _capture_inventory(doc, fail)
    for folder in (source, bundle):
        _check_capture_files(folder, active, fail)
    for name in sorted(active.keys() ^ references):
        fail('Screenshot reference mismatch: ' + name)
    return len(active)


def _check_release_metadata(m, fail):
    if (DOC / 'LICENSE').read_bytes() != (ROOT / 'LICENSE').read_bytes():
        fail('Canonical license copy differs')
    if set(p['chapter'] for p in m['pages']) != set(range(1, 8)):
        fail('Seven chapters required')
    version = re.escape(m['version'])
    version_sources = {
        'src/session_io.h': r'^#define LINER_VERSION_TEXT "Liner notes ' + version + r'"$',
        'ports/comms/liner-notes/Makefile': r'^DISTVERSION=[ \t]*' + version + r'$',
        'linux/rpm/liner-notes.spec': r'^Version:[ \t]*' + version + r'$',
        'linux/rpm/liner-notes-suse.spec': r'^Version:[ \t]*' + version + r'$',
        'debian/changelog': r'\Aliner-notes \(' + version + r'-[0-9]+\) ',
    }
    for name, pattern in version_sources.items():
        if not re.search(pattern, (ROOT / name).read_text(encoding='utf8'), re.M):
            fail('Manual version differs from ' + name)
    if m['source_commit'] != 'v' + m['version']:
        fail('Manual target tag differs from version')


def _check_migration_document(document, fail):
    if not document['destinations']:
        fail('Missing document destination: ' + document['source'])
    original = ROOT / document['archive']
    if not original.exists() or sha(original) != document['sha256']:
        fail('Original archive differs: ' + document['source'])
    for destination in document['destinations']:
        if not (DOC / (destination + '.md')).exists():
            fail('Unknown inventory destination: ' + destination)


def _check_migration_inventory(out, fail):
    inventories = ROOT / 'docs/development/manual-consolidation/inventory.json'
    if not inventories.exists():
        fail('Missing migration inventory')
        return
    inventory = json.loads(inventories.read_text(encoding='utf8'))
    known = {document['source'] for document in inventory['documents']}
    root_only = {'README.md', 'CHANGELOG.md', 'AGENTS.md', 'CODING_STYLE.md'}
    for p in ROOT.glob('*.md'):
        if p.name not in known and p.name not in root_only:
            fail('Unclassified root document: ' + p.name)
    if any(p.stem.lower() == 'coding_style' for p in out.rglob('*')):
        fail('Development standard found in public manual')
    for document in inventory['documents']:
        _check_migration_document(document, fail)
    for p in (ROOT / 'help/ja').glob('*.txt'):
        if p.as_posix().removeprefix(ROOT.as_posix() + '/') not in inventory['help_topics']:
            fail('Unclassified HELP topic: ' + p.name)


def _check_source_lock(fail):
    sources = json.loads(
        (ROOT / 'docs/development/manual-consolidation/source-lock.json').read_text(encoding='utf8')
    )
    for name, digest in sources.items():
        p = ROOT / name
        if not p.exists() or sha(p) != digest:
            fail('Source changed: review manual and refresh source-lock: ' + name)


def _check_html_links(out, fail):
    allpages = {p.resolve(): Page(p.read_text(encoding='utf8')) for p in out.rglob('*.html')}
    screenshot_refs = set()
    assets = (out / 'assets').resolve()
    linkcount = 0
    for p, parsed in allpages.items():
        if parsed.duplicates:
            fail(str(p) + ': duplicate IDs ' + str(parsed.duplicates))
        for href in parsed.links:
            u = urlsplit(href)
            if u.scheme or u.netloc:
                continue
            q = (p.parent / unquote(u.path)).resolve() if u.path else p
            if q.parent == assets and q.match('ui-*.png'):
                screenshot_refs.add(q.name)
            if q.is_dir():
                q = q / 'index.html'
            linkcount += 1
            if not q.is_relative_to(out.resolve()):
                fail(str(p) + ': link escapes bundle ' + href)
            elif not q.exists():
                fail(str(p) + ': missing ' + href)
            elif u.fragment and q in allpages and unquote(u.fragment) not in allpages[q].ids:
                fail(str(p) + ': missing anchor ' + href)
    return allpages, screenshot_refs, linkcount


def _check_publication_text(name, text, fail):
    if re.search(r'(?im)^#+[^\n]*(?:stage\s*\d|第\s*\d+\s*段階)', text):
        fail('Historical heading in ' + name)
    if re.search(
        r'(?im)(?:STAGE\d+\.md|evidence/stage|^#+\s*(?:検証結果|検証記録|開発成果))', text
    ):
        fail('Historical publication leak in ' + name)


def _check_markdown_links(name, text, fail):
    for href in re.findall(r'(?<!!)\[[^\]]*\]\(([^\s)]+)\)', text):
        u = urlsplit(href)
        if u.scheme or u.netloc:
            continue
        q = (DOC / unquote(u.path)).resolve() if u.path else DOC / (name + '.md')
        if not q.exists():
            fail('Missing Markdown link in ' + name + ': ' + href)
        elif (
            u.fragment
            and q.suffix == '.md'
            and unquote(u.fragment) not in Page(convert(q.read_text(encoding='utf8'))).ids
        ):
            fail('Missing Markdown anchor in ' + name + ': ' + href)


def _check_canonical_pages(book, m, fail):
    for p in m['pages']:
        name = p['id']
        text = (DOC / (name + '.md')).read_text(encoding='utf8')
        _check_publication_text(name, text, fail)
        for s in p['sources']:
            if not (ROOT / s).exists():
                fail('Missing evidence source ' + s)
        if (book / (name + '.md')).read_bytes() != (DOC / (name + '.md')).read_bytes():
            fail('Markdown mismatch ' + name)
        content = (book / (name + '.html')).read_text(encoding='utf8')
        match = re.search(r'<article id="manual-content">(.*?)</article>', content, re.S)
        if not match or match[1] != convert(text):
            fail('Rendered content mismatch ' + name)
        if '文書改訂 ' + m['revision'] not in content:
            fail('Wrong revision ' + name)
        _check_markdown_links(name, text, fail)


def _check_search_index(book, m, allpages, fail):
    search = (book / 'search-data.js').read_text(encoding='utf8')
    entries = json.loads(search.removeprefix('window.LINER_MANUAL_SEARCH=').rstrip('\n;'))
    current = {p['id'] + '.html' for p in m['pages']}
    for x in entries:
        u = urlsplit(x['url'])
        p = (book / u.path).resolve()
        if u.path not in current:
            fail('Non-current search result ' + x['url'])
        elif u.fragment and u.fragment not in allpages[p].ids:
            fail('Search anchor missing ' + x['url'])
    return entries


def _check_legacy_redirects(book, allpages, fail):
    redirects = json.loads((book / 'redirects.json').read_text(encoding='utf8'))
    fragments = 0
    legacy_anchor_entries = 0
    for x in redirects:
        legacy_anchor_entries += len(x['fragments'])
        if not (book / x['old']).exists():
            fail('Missing legacy URL ' + x['old'])
        for dest in [x['new'], *x['fragments'].values()]:
            u = urlsplit(dest)
            q = (book / u.path).resolve()
            fragments += bool(u.fragment)
            if not q.exists():
                fail('Broken redirect ' + dest)
            elif u.fragment and q in allpages and u.fragment not in allpages[q].ids:
                fail('Broken redirect anchor ' + dest)
    return redirects, fragments, legacy_anchor_entries


def _check_obsolete_claims(m, fail):
    # Historical claims must not regress into current instructions.
    combined = '\n'.join((DOC / (p['id'] + '.md')).read_text(encoding='utf8') for p in m['pages'])
    for forbidden in (
        'CHECK MODE AUTO',
        'GATHERREAD',
        'TALKOFF',
        'TALKON',
        '本文全体はCRLF改行を含めて16384',
        'SIGOPは担当ボードだけを管理でき、子へ権限を継承しません',
    ):
        if forbidden in combined:
            fail('Obsolete/invalid claim: ' + forbidden)


def _check_bundle_hashes(out, fail):
    lock = json.loads((out / 'bundle-hashes.json').read_text(encoding='utf8'))
    actual = {
        p.relative_to(out).as_posix(): sha(p)
        for p in out.rglob('*')
        if p.is_file() and p.name != 'bundle-hashes.json'
    }
    if actual != lock:
        fail('Bundle hashes differ')


def check(out):
    errors = []
    m = json.loads((DOC / 'manifest.json').read_text(encoding='utf8'))
    book = out / 'manual'

    def fail(text):
        errors.append(text)

    _check_release_metadata(m, fail)
    _check_migration_inventory(out, fail)
    _check_source_lock(fail)
    allpages, screenshot_refs, linkcount = _check_html_links(out, fail)
    _check_canonical_pages(book, m, fail)
    entries = _check_search_index(book, m, allpages, fail)
    redirects, fragments, legacy_anchor_entries = _check_legacy_redirects(book, allpages, fail)
    _check_obsolete_claims(m, fail)
    _check_bundle_hashes(out, fail)
    captures = check_captures(DOC / 'assets', out / 'assets', screenshot_refs, fail)
    report = dict(
        ui_screenshots=captures,
        ok=not errors,
        version=m['version'],
        revision=m['revision'],
        canonical_pages=len(m['pages']),
        chapters=7,
        html_pages=len(allpages),
        local_links_checked=linkcount,
        legacy_urls=len(redirects),
        legacy_anchor_entries=legacy_anchor_entries,
        legacy_target_fragments_checked=fragments,
        search_sections=len(entries),
        markdown_html_parity=True if not errors else None,
        errors=errors,
    )
    report['bundle_hashes_sha256'] = sha(out / 'bundle-hashes.json')
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return report


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('output', type=Path)
    ap.add_argument('--report', type=Path)
    a = ap.parse_args()
    r = check(a.output)
    if a.report:
        a.report.write_text(
            json.dumps(r, ensure_ascii=False, indent=2) + '\n', encoding='utf8', newline='\n'
        )
    sys.exit(0 if r['ok'] else 1)
