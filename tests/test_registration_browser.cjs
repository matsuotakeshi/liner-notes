const { chromium } = require('playwright');
const assert = require('node:assert/strict');
const path = require('node:path');
const captures = process.env.LN_REGISTRATION_CAPTURES;
async function capture(dialog, name) {
  if (!captures) return;
  // Only the two synthetic dialogs. Never capture the profile or secret input.
  assert.equal(await dialog.locator('input:visible').count(), 0);
  await dialog.screenshot({ path: path.join(captures, name + '.png'), animations: 'disabled' });
}

(async () => {
  const browser = await chromium.launch({ headless: true });
  try {
    for (const [lang, login] of [
      ['ja', 'ln00002'],
      ['en', 'ln00003'],
    ]) {
      const page = await browser.newPage();
      const errors = [];
      page.on('pageerror', (e) => errors.push(e.message));
      await page.addInitScript((value) => localStorage.setItem('ln-web-language', value), lang);
      await page.goto(process.argv[2]);
      await page.locator('.hero').waitFor();
      await page.locator('#login-button').click();
      const dialog = page.locator('#dialog[open]');
      await dialog.locator('[data-switch]').click();
      await dialog.locator('[data-auto-id]').waitFor();
      for (const name of ['login', 'password']) {
        const field = dialog.locator('[name=' + name + ']');
        assert((await field.isHidden()) && (await field.isDisabled()));
      }
      await capture(dialog, 'register-' + lang);
      await dialog.locator('[type=submit]').click();
      const field = page.locator('#main > .dialogue input[name=line]');
      // Each reply replaces the form. Wait for the old field to leave the DOM.
      for (const line of [...Array(14).fill(''), 'Y']) {
        const old = await field.elementHandle();
        assert.equal(await old.getAttribute('type'), 'text');
        await old.fill(line);
        await old.press('Enter');
        await page.waitForFunction((node) => !node.isConnected, old);
        await old.dispose();
      }
      const password = page.locator('#main > .dialogue input[type=password]');
      await password.fill('browser-test-password');
      await password.press('Enter');
      await dialog.locator('[data-status=pending] span[lang=' + lang + ']').waitFor();
      assert.equal(await dialog.locator('[data-issued-id]').innerText(), login);
      assert(await dialog.locator('[data-status=active]').isHidden());
      assert(await page.locator('#login-button').isVisible());
      assert(!(await page.locator('#logout-button').isVisible()));
      await capture(dialog, 'pending-' + lang);
      assert.deepEqual(errors, []);
      await page.close();
      console.log('PASS Web automatic ID, detailed form and pending notice', lang);
    }
  } finally {
    await browser.close();
  }
})().catch((e) => {
  console.error(e);
  process.exitCode = 1;
});
