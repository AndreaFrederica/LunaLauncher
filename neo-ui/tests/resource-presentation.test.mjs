// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { pathToFileURL } from 'node:url';

const file = new URL('../src/themes/pcl/pages/download/resourcePresentation.ts', import.meta.url);
const source = stripTypeScriptTypes(readFileSync(file, 'utf8'));
const moduleUrl = `data:text/javascript;base64,${Buffer.from(source).toString('base64')}`;
const { resourceLinks, resourceUrl } = await import(moduleUrl);
const links = item => resourceLinks(item, 'curseforge', id => id, key => key.split('.')[1]);

test('ModularUI UF: one public CurseForge page and one source, not ID/slug aliases', () => {
  const url = 'https://www.curseforge.com/minecraft/mc-mods/modularui-uf';
  const repo = 'https://github.com/Example/ModularUI';
  const id = 'https://www.curseforge.com/projects/123';
  const actual = links({ provider: 'curseforge', projectId: '123', providerUrl: id, websiteUrl: url,
    sourceUrl: repo, providerMeta: { curseforge: { providerUrl: id, projectUrl: url, sourceUrl: repo + '/' } },
    providerLinks: { curseforge: { url: id } }, mcmod: { curseForgeId: '123', url: 'https://www.mcmod.cn/class/1.html' } });
  assert.deepEqual(actual, [{ label: 'curseforge', url }, { label: 'mcmodLink', url: 'https://www.mcmod.cn/class/1.html' },
    { label: 'sourceCode', url: repo }]);
});

test('merged providers keep distinct destinations, reject fake official domains and unsafe fallback links', () => {
  const actual = links({ provider: 'modrinth', slug: 'example', providerUrl: 'https://modrinth.com/mod/id',
    providerMeta: { modrinth: { projectUrl: 'https://notmodrinth.com/home', sourceUrl: 'javascript:alert(1)' },
      CurseForge: 'https://www.curseforge.com/projects/42' }, websiteUrl: 'https://notmodrinth.com/home/',
    providerLinks: { curseforge: 'https://www.curseforge.com/projects/42/', lunapost: 'file:///tmp' },
    mcmod: { url: 'data:text/html,abc', searchUrl: 'https://www.mcmod.cn/search?q=example' } });
  assert.deepEqual(Object.fromEntries(actual.map(link => [link.label, link.url])), {
    curseforge: 'https://www.curseforge.com/projects/42', modrinth: 'https://modrinth.com/mod/id',
    mcmodLink: 'https://www.mcmod.cn/search?q=example', projectPage: 'https://notmodrinth.com/home/' });
  assert.equal(actual.length, 4);
  assert.deepEqual(links({ provider: 'lunapost', slug: 'a b' }), [{ label: 'lunapost', url: 'https://lunapost.sirrus.cc/projects/a%20b' }]);
});

test('native opener accepts only absolute HTTP(S) without credentials or control characters', () => {
  for (const url of ['javascript:alert(1)', 'data:text/html,hi', 'file:///x', '//host', '/x', 'https://',
    'https://good.test@evil.test', 'https://host\\next', 'https://h\nost', 'tauri://localhost', null]) {
    assert.equal(resourceUrl(url), '', String(url));
  }
  assert.equal(resourceUrl('  HTTP://EXAMPLE.ORG:80/path?a=1&b=2  '), 'http://example.org/path?a=1&b=2');
});

// Exercise the WebView-facing parser in a real DOM without a dev server or app build.
const browser = [process.env.CHROME_BIN, 'C:/Program Files/Google/Chrome/Application/chrome.exe',
  'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', '/usr/bin/chromium', '/usr/bin/google-chrome',
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'].find(path => path && existsSync(path));
test('inert HTML/Markdown rendering and delegated clicks in Chromium', { skip: !browser && 'Set CHROME_BIN to run DOM checks' }, () => {
  const dir = mkdtempSync(join(tmpdir(), 'luna-resource-dom-'));
  try {
    const page = join(dir, 'check.html');
    writeFileSync(page, `<!doctype html><meta charset="utf-8"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'nonce-test' data:">
      <main></main><script type="module" nonce="test">
      import { resourceDescription as render, resourceSummary, openDescriptionLink } from '${moduleUrl}';
      const root = document.querySelector('main');
      const check = (condition, name) => { if (!condition) throw Error(name); };
      try {
        root.innerHTML = render('<ul><li>animations</li><li>easy syncing</li></ul><p>old version <a href="https://example.org/old?a=1&amp;b=2" target="_self" onclick="bad()"><b>ModularUI</b></a></p>');
        check(root.querySelectorAll('ul > li').length === 2 && !root.textContent.includes('</li>'), 'list');
        const link = root.querySelector('a');
        check(link.target === '_blank' && link.rel === 'noopener noreferrer' && link.attributes.length === 3, 'attributes');
        const opened = [];
        root.addEventListener('click', event => openDescriptionLink(event, url => opened.push(url)));
        const event = new MouseEvent('click', { bubbles: true, cancelable: true });
        link.querySelector('b').dispatchEvent(event);
        check(event.defaultPrevented && opened.length === 1 && opened[0] === 'https://example.org/old?a=1&b=2', 'opener');
        root.innerHTML = render('<a href="/linkout?remoteUrl=https%3A%2F%2Fexample.org%2Fnotes">Changes</a>' +
          '<a href="linkout?remoteUrl=file%3A%2F%2F%2Fx">Local</a>');
        check(root.querySelectorAll('a').length === 1 && root.querySelector('a').href === 'https://example.org/notes', 'CurseForge linkout');
        root.innerHTML = render('<section><p class="hack" id="attack" style="color:red" onmouseover="bad()">ok &amp; safe</p></section>' +
          '<script>bad()<\\/script><style>bad()</style><img src="https://invalid.example/pixel" onerror="bad()"><iframe srcdoc="bad()"></iframe>' +
          '<svg><a href="https://invalid.example">bad()</a></svg><math><mi>bad()</mi></math><form><input></form>' +
          '<a href="jav&#x61;script:bad()">text</a><a href="data:text/html,bad">data</a><a href="//host">relative</a>');
        check(root.innerHTML === '<p>ok &amp; safe</p>textdatarelative', 'unsafe markup: ' + root.innerHTML);
        check(render('<script>bad()<\\/script>') === '' && render('  ') === '', 'empty');
        check(render('&lt;ul&gt;&lt;li&gt;one&lt;/li&gt;&lt;/ul&gt;') === '<ul><li>one</li></ul>', 'encoded block');
        check(render('&lt;a href=&quot;javascript:bad()&quot;&gt;old&lt;/a&gt;') === 'old', 'encoded unsafe link');
        check(render('**site** <https://example.org>').includes('<strong>site</strong> &lt;https://example.org&gt;'), 'plain angle brackets');
        check(render('<code>&lt;img&gt;</code>') === '<code>&lt;img&gt;</code>', 'literal example');
        check(resourceSummary('<p>One</p><ul><li>Two</li><li>Three</li></ul>') === 'One Two Three', 'list summary');
        root.innerHTML = render('# Title\\n**bold** 1 < 2 & 3\\n[site](https://example.org/) [bad](file:///tmp)');
        check(root.querySelector('h4')?.textContent === 'Title' && root.querySelector('strong')?.textContent === 'bold' && root.textContent.includes('1 < 2 & 3') && root.querySelectorAll('a').length === 1, 'Markdown');
        document.body.textContent = 'DOM_PASS';
      } catch (error) { document.body.textContent = 'DOM_FAIL: ' + error; }
      </script>`);
    const result = spawnSync(browser, ['--headless', '--disable-gpu', '--no-first-run', '--disable-background-networking',
      '--disable-sync', '--no-default-browser-check', '--user-data-dir=' + join(dir, 'profile'), '--dump-dom', pathToFileURL(page).href],
      { encoding: 'utf8', windowsHide: true, timeout: 30000 });
    assert.ifError(result.error);
    assert.equal(result.status, 0, result.stderr);
    assert.ok(result.stdout.includes('<body>DOM_PASS</body>'), result.stdout.slice(0, 500));
  } finally {
    rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
  }
});
