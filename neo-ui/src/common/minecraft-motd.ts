// SPDX-License-Identifier: MPL-2.0

export interface MotdSegment {
  text: string;
  color?: string;
  bold?: boolean;
  italic?: boolean;
  underline?: boolean;
  strikethrough?: boolean;
}

export interface LiveServerEntry {
  name: string;
  ip: string;
  icon: string;
  status: 'idle' | 'pinging' | 'online' | 'offline';
  latencyMs: number | null;
  playersOnline: number | null;
  playersMax: number | null;
  version: string;
  motdSegments: MotdSegment[];
  error: string;
}

const LEGACY_COLORS: Record<string, string> = {
  '0': '#000000',
  '1': '#0000aa',
  '2': '#00aa00',
  '3': '#00aaaa',
  '4': '#aa0000',
  '5': '#aa00aa',
  '6': '#ffaa00',
  '7': '#aaaaaa',
  '8': '#555555',
  '9': '#5555ff',
  a: '#55ff55',
  b: '#55ffff',
  c: '#ff5555',
  d: '#ff55ff',
  e: '#ffff55',
  f: '#ffffff',
};

const NAMED_COLORS: Record<string, string> = {
  black: '#000000',
  dark_blue: '#0000aa',
  dark_green: '#00aa00',
  dark_aqua: '#00aaaa',
  dark_red: '#aa0000',
  dark_purple: '#aa00aa',
  gold: '#ffaa00',
  gray: '#aaaaaa',
  dark_gray: '#555555',
  blue: '#5555ff',
  green: '#55ff55',
  aqua: '#55ffff',
  red: '#ff5555',
  light_purple: '#ff55ff',
  yellow: '#ffff55',
  white: '#ffffff',
};

function resolveMcColor(value: unknown): string | undefined {
  if (typeof value !== 'string') return undefined;
  const trimmed = value.trim().toLowerCase();
  if (/^#[0-9a-f]{6}$/.test(trimmed)) return trimmed;
  return NAMED_COLORS[trimmed];
}

function parseLegacyString(
  text: string,
  inherited: Omit<MotdSegment, 'text'>,
  out: MotdSegment[],
) {
  let state: Omit<MotdSegment, 'text'> = { ...inherited };
  let buffer = '';
  const flush = () => {
    if (!buffer) return;
    out.push({ text: buffer, ...state });
    buffer = '';
  };

  for (let i = 0; i < text.length; i++) {
    const ch = text[i];
    if ((ch === '§' || ch === '\u00a7') && i + 1 < text.length) {
      const code = text[i + 1]!.toLowerCase();
      flush();
      i++;
      if (LEGACY_COLORS[code]) {
        state = { color: LEGACY_COLORS[code] };
      } else if (code === 'l') {
        state = { ...state, bold: true };
      } else if (code === 'o') {
        state = { ...state, italic: true };
      } else if (code === 'n') {
        state = { ...state, underline: true };
      } else if (code === 'm') {
        state = { ...state, strikethrough: true };
      } else if (code === 'r') {
        state = {};
      }
      continue;
    }
    buffer += ch;
  }
  flush();
}

function walkComponent(
  node: unknown,
  inherited: Omit<MotdSegment, 'text'>,
  out: MotdSegment[],
) {
  if (node === null || node === undefined) return;
  if (typeof node === 'string') {
    parseLegacyString(node, inherited, out);
    return;
  }
  if (Array.isArray(node)) {
    for (const item of node) walkComponent(item, inherited, out);
    return;
  }
  if (typeof node === 'object') {
    const record = node as Record<string, unknown>;
    const current: Omit<MotdSegment, 'text'> = {
      color: resolveMcColor(record.color) ?? inherited.color,
      bold: typeof record.bold === 'boolean' ? record.bold : inherited.bold,
      italic: typeof record.italic === 'boolean' ? record.italic : inherited.italic,
      underline: typeof record.underlined === 'boolean' ? record.underlined : inherited.underline,
      strikethrough: typeof record.strikethrough === 'boolean' ? record.strikethrough : inherited.strikethrough,
    };
    if (typeof record.text === 'string' && record.text.length > 0) {
      parseLegacyString(record.text, current, out);
    } else if (typeof record.translate === 'string' && record.translate.length > 0) {
      parseLegacyString(record.translate, current, out);
    }
    if (Array.isArray(record.extra)) {
      for (const child of record.extra) walkComponent(child, current, out);
    }
  }
}

export function renderMotdSegments(description: unknown): MotdSegment[] {
  const out: MotdSegment[] = [];
  walkComponent(description, {}, out);
  return out;
}

export function motdSegmentStyle(segment: MotdSegment): Record<string, string> {
  const style: Record<string, string> = {};
  if (segment.color) style.color = segment.color;
  if (segment.bold) style.fontWeight = '700';
  if (segment.italic) style.fontStyle = 'italic';
  const decos: string[] = [];
  if (segment.underline) decos.push('underline');
  if (segment.strikethrough) decos.push('line-through');
  if (decos.length) style.textDecoration = decos.join(' ');
  return style;
}

export function normalizeServerIcon(icon: unknown): string {
  if (typeof icon !== 'string') return '';
  const trimmed = icon.trim();
  if (!trimmed) return '';
  if (trimmed.startsWith('data:image/')) return trimmed;
  return `data:image/png;base64,${trimmed}`;
}

export function pingLatencyClass(ms: number | null | undefined): 'good' | 'fair' | 'poor' | 'offline' {
  if (typeof ms !== 'number' || !Number.isFinite(ms)) return 'offline';
  if (ms < 80) return 'good';
  if (ms < 180) return 'fair';
  return 'poor';
}

export function mapRawServer(server: any): LiveServerEntry {
  return {
    name: String(server?.name || server?.ip || ''),
    ip: String(server?.ip || ''),
    icon: normalizeServerIcon(server?.icon),
    status: 'pinging',
    latencyMs: null,
    playersOnline: null,
    playersMax: null,
    version: '',
    motdSegments: [],
    error: '',
  };
}

export function applyPingResult(entry: LiveServerEntry, ping: any) {
  entry.status = 'online';
  entry.error = '';
  entry.latencyMs = typeof ping?.latencyMs === 'number' ? ping.latencyMs : null;
  const players = ping?.players;
  entry.playersOnline = typeof players?.online === 'number'
    ? players.online
    : (typeof ping?.onlinePlayers === 'number' ? ping.onlinePlayers : null);
  entry.playersMax = typeof players?.max === 'number' ? players.max : null;
  entry.version = String(ping?.version?.name || '');
  const favicon = normalizeServerIcon(ping?.favicon);
  if (favicon) entry.icon = favicon;
  entry.motdSegments = renderMotdSegments(ping?.description ?? ping?.motd ?? '');
}
