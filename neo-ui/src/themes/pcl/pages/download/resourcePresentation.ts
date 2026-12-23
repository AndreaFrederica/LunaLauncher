// SPDX-License-Identifier: MPL-2.0
// Provider data is untrusted, including URLs sent to the native opener.
export function resourceUrl(value: unknown): string {
  if (typeof value !== 'string') return '';
  const raw = value.trim();
  if (!/^https?:\/\/[^/\\]/i.test(raw) || /[\u0000-\u001f\u007f\\]/.test(raw)) return '';
  try {
    const url = new URL(raw);
    return url.username || url.password ? '' : url.href;
  } catch {
    return '';
  }
}

function anchor(url: string) {
  const link = document.createElement('a');
  link.href = url;
  link.target = '_blank';
  link.rel = 'noopener noreferrer';
  return link;
}

const formatting = new Set(['p', 'br', 'hr', 'div', 'ul', 'ol', 'li', 'strong', 'b', 'em', 'i', 'u', 's',
  'del', 'code', 'pre', 'blockquote', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'sub', 'sup', 'table', 'thead', 'tbody', 'tr', 'th', 'td']);
const discard = new Set(['script', 'style', 'iframe', 'object', 'embed', 'template', 'noscript', 'form',
  'textarea', 'select', 'button', 'audio', 'video', 'canvas', 'title', 'noembed', 'noframes', 'xmp', 'plaintext']);

// Parse in inert template contents: no image loads or custom element upgrades. Never
// transplant provider nodes or attributes into the page, even on unknown wrappers.
function copyDescription(source: Node, output: HTMLElement) {
  for (const child of Array.from(source.childNodes)) {
    if (child.nodeType === Node.TEXT_NODE) {
      output.append(child.textContent || '');
      continue;
    }
    if (!(child instanceof HTMLElement)) continue;
    const tag = child.localName;
    if (discard.has(tag)) continue;
    if (tag === 'img') {
      output.append(child.getAttribute('alt') || '');
      continue;
    }
    // CurseForge changelogs sometimes wrap external links in a relative linkout URL.
    let href = tag === 'a' ? child.getAttribute('href') : null;
    if (href && /^\/?linkout\?/i.test(href))
      href = new URLSearchParams(href.slice(href.indexOf('?') + 1)).get('remoteUrl');
    const url = resourceUrl(href);
    const safe = url ? anchor(url) : formatting.has(tag) ? document.createElement(tag) : output;
    if (safe !== output) output.append(safe);
    copyDescription(child, safe);
  }
}

// Keep the standalone view's lightweight Markdown support. Match only input
// text; never apply Markdown replacements to an HTML attribute or generated tag.
function markdown(value: string, output: HTMLElement) {
  for (const line of value.split(/\r?\n/)) {
    const heading = /^#{1,6}\s+/.exec(line);
    const block = document.createElement(heading ? 'h4' : 'div');
    const text = line.slice(heading?.[0].length || 0);
    if (!text) block.append(document.createElement('br'));
    let start = 0;
    for (const match of text.matchAll(/\*\*([^*]+)\*\*|!?\[([^\]]{1,1024})\]\(([^)\s]+)\)/g)) {
      block.append(text.slice(start, match.index));
      const url = match[0].startsWith('!') ? '' : resourceUrl(match[3]);
      const inline = url ? anchor(url) : document.createElement(match[1] ? 'strong' : 'span');
      inline.textContent = match[1] || match[2];
      block.append(inline);
      start = match.index! + match[0].length;
    }
    block.append(text.slice(start));
    output.append(block);
  }
}

function htmlDescription(text: string) {
  const encoded = /^&lt;(?:p|div|ul|ol|li|a|span|strong|br|h[1-6])\b/i.test(text);
  if (!encoded && !/<(?:!|\/?[a-z][\w-]*(?:\s|\/?>))/i.test(text)) return null;
  const input = document.createElement('template');
  input.innerHTML = text;
  // Decode an entity-encoded block once, never text inside actual code samples.
  if (encoded && !input.content.childElementCount) input.innerHTML = input.content.textContent || '';
  const output = document.createElement('div');
  copyDescription(input.content, output);
  return output;
}

export function resourceSummary(value: string) {
  const body = htmlDescription(value.trim());
  if (!body) return value;
  for (const block of Array.from(body.querySelectorAll('p,div,li,br,h1,h2,h3,h4,h5,h6'))) block.after(' ');
  return body.textContent?.replace(/\s+/g, ' ').trim() || '';
}

export function resourceDescription(value: unknown): string {
  const text = typeof value === 'string' ? value.trim() : '';
  if (!text) return '';
  const html = htmlDescription(text);
  const output = html || document.createElement('div');
  if (!html) markdown(text, output);
  return output.textContent?.trim() ? output.innerHTML : '';
}

export function openDescriptionLink(event: MouseEvent, open: (url: string) => void) {
  const link = event.target instanceof Element ? event.target.closest('a') : null;
  if (!link) return;
  event.preventDefault();
  const url = resourceUrl(link.getAttribute('href'));
  if (url) open(url);
}

const hosts = new Map([['curseforge', 'curseforge.com'], ['modrinth', 'modrinth.com'], ['lunapost', 'lunapost.sirrus.cc']]);
function official(provider: string, url: string) {
  const host = hosts.get(provider);
  if (!url || !host) return false;
  const name = new URL(url).hostname;
  return name === host || name.endsWith('.' + host);
}

export function resourceLinks(project: any, fallback: string, providerLabel: (id: string) => string, t: (key: string) => string) {
  const links: Array<{ label: string; url: string }> = [];
  const seen = new Set<string>();
  const aliases = new Set<string>();
  const platforms = new Map<string, string>();
  const homepages: string[] = [];
  const sources = [project?.sourceUrl];
  const add = (label: string, raw: unknown) => {
    const url = resourceUrl(raw);
    if (!url) return;
    const key = url.replace(/\/$/, '');
    if (seen.has(key)) return;
    seen.add(key);
    links.push({ label, url });
  };
  const platform = (id: string, raw: unknown) => {
    const url = resourceUrl(raw);
    if (!id || !url) return;
    // A provider can report both a numeric project URL and a public slug.
    if (!platforms.has(id)) platforms.set(id, url);
    aliases.add(url.replace(/\/$/, ''));
  };
  const primary = String(project?.provider || fallback || '').toLowerCase();
  for (const [key, raw] of Object.entries(project?.providerMeta || {})) {
    const id = key.toLowerCase();
    const data: any = typeof raw === 'string' ? { providerUrl: raw } : raw || {};
    const page = resourceUrl(data.projectUrl);
    if (official(id, page)) platform(id, page);
    else if (page) homepages.push(page);
    platform(id, data.providerUrl);
    sources.push(data.sourceUrl);
  }
  const website = resourceUrl(project?.websiteUrl);
  if (official(primary, website)) platform(primary, website);
  else if (website) homepages.unshift(website);
  platform(primary, project?.providerUrl);
  for (const [key, raw] of Object.entries(project?.providerLinks || {})) {
    platform(key.toLowerCase(), typeof raw === 'string' ? raw : (raw as { url?: string })?.url);
  }
  const id = project?.projectId || project?.slug;
  const mcmod = project?.mcmod;
  const modrinth = (primary === 'modrinth' && (project?.slug || id)) || mcmod?.modrinthId;
  const curseforge = (primary === 'curseforge' && id) || mcmod?.curseForgeId;
  if (modrinth) platform('modrinth', `https://modrinth.com/mod/${encodeURIComponent(modrinth)}`);
  if (curseforge) platform('curseforge', `https://www.curseforge.com/projects/${encodeURIComponent(curseforge)}`);
  if (primary === 'lunapost' && id) platform(primary, `https://lunapost.sirrus.cc/projects/${encodeURIComponent(project?.slug || id)}`);
  for (const [key, url] of platforms) add(providerLabel(key), url);
  for (const url of aliases) seen.add(url);
  add(t('resource.mcmodLink'), resourceUrl(mcmod?.url) || mcmod?.searchUrl);
  for (const url of sources) add(t('resource.sourceCode'), url);
  for (const url of homepages) add(t('resource.projectPage'), url);
  return links;
}
