// The caller supplies UTF-8 from scope.py. Do not evaluate JS or load project plugins.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const prettier = require('prettier');
const espree = require('espree');
const parse5 = require('parse5');
const css = require('css-tree');
const { Linter } = require('eslint');
const options = {
  printWidth: 100,
  tabWidth: 2,
  endOfLine: 'lf',
  singleQuote: true,
  objectWrap: 'collapse',
  bracketSameLine: true,
  htmlWhitespaceSensitivity: 'strict',
  embeddedLanguageFormatting: 'off',
};

function verifyVersions() {
  for (const [pkg, pin] of Object.entries(require('./package.json').devDependencies)) {
    const manifest = path.join(__dirname, 'node_modules', pkg, 'package.json');
    assert.equal(JSON.parse(fs.readFileSync(manifest, 'utf8')).version, pin, pkg);
  }
}

function language(name) {
  if (name.endsWith('.cjs')) return 'commonjs';
  return name.endsWith('/manual.js') ? 'script' : 'module';
}

function lint(name, source) {
  const rules = {
    'no-dupe-args': 'error',
    'no-dupe-keys': 'error',
    'no-duplicate-case': 'error',
    'no-const-assign': 'error',
    'no-unsafe-finally': 'error',
    'no-async-promise-executor': 'error',
  };
  const messages = new Linter().verify(
    source,
    { languageOptions: { ecmaVersion: 2024, sourceType: language(name) }, rules },
    { allowInlineConfig: false },
  );
  for (const diagnostic of messages) {
    throw new Error(name + ':' + diagnostic.line + ' ' + diagnostic.message);
  }
}

function jsTree(text, name) {
  const tree = espree.parse(text, { ecmaVersion: 2024, sourceType: language(name), comment: true });
  // Ignore source offsets and ordinary quote choices, but retain template raw strings.
  return JSON.stringify(tree, function (key, value) {
    if (this.type && ['start', 'end', 'loc', 'range'].includes(key)) return undefined;
    if (key === 'raw' && this.type === 'Literal') return undefined;
    return typeof value === 'bigint' ? String(value) : value;
  });
}

function htmlTree(text, name) {
  const doc = name.endsWith('/index.html') ? parse5.parse(text) : parse5.parseFragment(text);
  function visit(node, preserve = false) {
    if (node.nodeName === '#text')
      return preserve ? node.value : node.value.replace(/[\t\n\f\r ]+/g, ' ');
    const exact =
      preserve || ['pre', 'textarea', 'script', 'style', 'title'].includes(node.tagName);
    const children = (node.content || node).childNodes
      ?.map((child) => visit(child, exact))
      .filter((value) => value !== ' ' || exact);
    return [
      node.nodeName,
      node.namespaceURI,
      node.attrs,
      node.data,
      node.name,
      node.publicId,
      node.systemId,
      children,
    ];
  }
  return JSON.stringify(visit(doc));
}

function cssTree(text) {
  const tree = css.parse(text, {
    parseCustomProperty: true,
    onParseError(error) {
      throw error;
    },
  });
  css.walk(tree, (node) => {
    if (node.type === 'AttributeSelector' && node.value?.type === 'Identifier') {
      node.value = { type: 'String', value: node.value.name };
    }
    if (['Number', 'Dimension', 'Percentage'].includes(node.type)) {
      node.value = node.value.replace(/^(-?)\./, (_, sign) => sign + '0.');
    }
  });
  return css.generate(tree);
}

function signature(name, source) {
  if (name.endsWith('.css')) return cssTree(source);
  if (name.endsWith('.html')) return htmlTree(source, name);
  return jsTree(source, name);
}

function equivalent(name, before, after) {
  if (signature(name, before) !== signature(name, after))
    throw new Error('Structure changed: ' + name);
}

async function formatOne(name, source) {
  const config = { ...options, filepath: name };
  const out = await prettier.format(source, config);
  if ((await prettier.format(out, config)) !== out) throw new Error('Unstable format: ' + name);
  equivalent(name, source, out);
  if (name.endsWith('.js') || name.endsWith('.cjs')) lint(name, out);
  return out;
}

async function main() {
  verifyVersions();
  const files = JSON.parse(fs.readFileSync(0, 'utf8'));
  const output = {};
  for (const [name, source] of Object.entries(files)) output[name] = await formatOne(name, source);
  process.stdout.write(JSON.stringify(output));
}

if (require.main === module)
  main().catch((error) => {
    console.error(error);
    process.exitCode = 1;
  });
module.exports = { verifyVersions, options, formatOne, equivalent, lint };
