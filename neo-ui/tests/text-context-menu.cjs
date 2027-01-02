// SPDX-License-Identifier: MPL-2.0
// Serve dist/spa on port 4187 or set NEO_URL to a running frontend.
const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright');
const assert = require('node:assert/strict');
const base = process.env.NEO_URL || 'http://127.0.0.1:4187/';

(async () => {
  const browser = await chromium.launch({ executablePath: process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE });
  try {
    for (const mode of ['default', 'melody', 'debug']) {
      const page = await browser.newPage();
      page.setDefaultTimeout(6000);
      if (mode === 'debug') await page.addInitScript(() => {
        localStorage.setItem('luna-neo-ui.preferences', JSON.stringify({ debugMode: true }));
      });
      await page.goto(mode === 'melody' ? base + '?theme=melody' : base);
      const root = page.locator(mode === 'melody' ? '.melody-theme-root' : '#q-app');
      await root.locator('> *').first().waitFor({ state: 'attached' });
      await root.evaluate(el => {
        const panel = document.createElement('div');
        panel.id = 'edit-test';
        panel.style.cssText = 'position:fixed;top:50px;left:50px;z-index:2147483647;background:white;user-select:text';
        panel.innerHTML = '<input><textarea readonly>日志</textarea><div contenteditable>编辑</div>' +
          '<div><span style="user-select:text">选中文字复制</span></div><div class="blank">空白</div>';
        el.append(panel);
        window.addEventListener('contextmenu', event => { window.cancelled = event.defaultPrevented; });
      });
      const panel = page.locator('#edit-test');
      async function check(selector, cancelled) {
        await page.evaluate(() => { window.cancelled = undefined; });
        await panel.locator(selector).click({ button: 'right' });
        assert.equal(await page.evaluate(() => window.cancelled), cancelled, mode + ' ' + selector);
      }
      for (const selector of ['input', 'textarea', '[contenteditable]']) await check(selector, false);
      await panel.locator('span').evaluate(el => window.getSelection().selectAllChildren(el));
      await check('span', false);
      assert.equal(await page.evaluate(() => window.getSelection().toString()), '选中文字复制');
      assert.equal(await page.locator('.melody-menu').count(), 0);
      await check('.blank', mode !== 'debug');
      if (mode === 'melody') await page.locator('.melody-menu').waitFor();
      await page.close();
      console.log(mode, 'passed');
    }
  } finally {
    await browser.close();
  }
})().catch(error => { console.error(error); process.exitCode = 1; });
