// Compare reviewed templates without running their scripts or connecting to a BBS.
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const { createHash } = require('node:crypto');
const { chromium } = require('playwright');
const { verifyVersions, formatOne, equivalent, lint } = require('./format.cjs');
const index = 'webui/templates/index.html';
const components = 'webui/templates/components.html';
const style = 'webui/static/style.css';
const manual = ['docs/manual/assets/style.css', 'docs/manual/assets/manual.css'];

function rejectChanges() {
  const cases = [
    ['x.js', 'const a=" ";', 'const a="";'],
    ['x.cjs', 'f(a,b);', 'f(b,a);'],
    ['x.js', 'raw`\\n`', 'raw`\n`'],
    ['x.css', '.a .b{margin:1px}', '.a.b{margin:1px}'],
    ['x.css', 'a{color:red;color:blue}', 'a{color:blue;color:red}'],
    [components, '<template><p id="a"></p></template>', '<template><p id="b"></p></template>'],
    [components, '<textarea> a</textarea>', '<textarea>a</textarea>'],
    [index, '<body>{{components}}</body>', '<body>{{ components }}</body>'],
  ];
  for (const triple of cases) assert.throws(() => equivalent(...triple), /Structure changed/);
  assert.throws(() => lint('bad.js', 'const c=1; c=2;'), /constant/);
  console.log('Rejected', cases.length, 'structural changes and one const assignment');
}

// An optional full base SHA checks the actual committed diff as well as the dry run.
async function pair(base) {
  const files = [index, components, style, ...manual];
  const before = {},
    after = {};
  if (base) assert.match(base, /^[0-9a-f]{40}$/);
  for (const name of files) {
    const actual = fs.readFileSync(name, 'utf8');
    before[name] = base
      ? execFileSync('git', ['show', base + ':' + name], { encoding: 'utf8' })
      : actual;
    after[name] = await formatOne(name, before[name]);
    if (base) assert.equal(actual, after[name], name + ' is not the exact formatter output');
  }
  return [before, after];
}

function assemble(files) {
  assert.equal(files[index].split('{{components}}').length, 2);
  return files[index].replace('{{components}}', () => files[components]);
}

async function capture(page, tag) {
  const layout = await page.evaluate(async () => {
    await document.fonts.ready;
    const mount = document.querySelector('.terminal-mount')?.getBoundingClientRect();
    if (mount && (!mount.width || !mount.height)) throw Error('Empty terminal');
    return [
      document.body.innerText,
      Array.from(document.querySelectorAll('body *'), (el) => {
        const { x, y, width, height } = el.getBoundingClientRect();
        return [el.tagName, el.id, x, y, width, height];
      }),
    ];
  });
  const png = await page.screenshot({ fullPage: true, animations: 'disabled', caret: 'hide' });
  return [tag, layout, createHash('sha256').update(png).digest('hex')];
}

async function scenes(browser, files) {
  const page = await browser.newPage({ locale: 'ja-JP', reducedMotion: 'reduce' });
  await page.route('**/*', (route) => route.abort());
  const output = [];
  try {
    const csp =
      '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; style-src \'unsafe-inline\'">';
    await page.setContent(assemble(files).replace('<head>', '<head>' + csp));
    await page.addStyleTag({ content: files[style] });
    const ids = await page.locator('template').evaluateAll((nodes) => nodes.map((n) => n.id));
    assert.deepEqual(ids, [
      'template-auth',
      'template-registration',
      'template-compose',
      'template-upload',
      'template-profile',
    ]);
    for (const width of [390, 760, 761, 1280]) {
      await page.setViewportSize({ width, height: 800 });
      await page.evaluate(() => {
        document.querySelector('#main').innerHTML =
          '<div class="browser-terminal"><div class="terminal-mount"></div></div>';
      });
      output.push(await capture(page, width + ' terminal'));
      for (const id of ids) {
        await page.evaluate((key) => {
          document
            .querySelector('#dialog-body')
            .replaceChildren(document.getElementById(key).content.cloneNode(true));
          document.querySelector('#dialog').showModal();
        }, id);
        output.push(await capture(page, width + ' ' + id));
        await page.evaluate(() => document.querySelector('#dialog').close());
      }
    }
    await page.setContent(
      '<!doctype html><head>' +
        csp +
        '</head><body class="manual-body"><main class="manual-article"><h1>検索 Search</h1><p>Guide</p><pre> a  b </pre></main></body>',
    );
    for (const name of manual) await page.addStyleTag({ content: files[name] });
    for (const width of [390, 1280]) {
      await page.setViewportSize({ width, height: 800 });
      output.push(await capture(page, width + ' manual'));
    }
    return output;
  } finally {
    await page.close();
  }
}

async function main() {
  verifyVersions();
  rejectChanges();
  const [original, candidate] = await pair(process.argv[2]);
  const browser = await chromium.launch({
    args: ['--disable-gpu'],
    executablePath: process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH,
  });
  try {
    const before = await scenes(browser, original);
    const after = await scenes(browser, candidate);
    for (const [i, [title, layout, pixels]] of before.entries()) {
      assert.deepEqual(after[i][1], layout, title + ' text or geometry changed');
      assert.equal(after[i][2], pixels, title + ' pixels changed');
    }
    console.log(
      'Matched text, boxes, and screenshot hashes in',
      before.length,
      'comparisons',
      browser.version(),
    );
  } finally {
    await browser.close();
  }
}
main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
