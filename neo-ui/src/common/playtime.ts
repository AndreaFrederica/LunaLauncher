// SPDX-License-Identifier: MPL-2.0

export function instancePlayTimeSeconds(instance: any): number {
  const raw = instance?.lifecycle?.playTimeSeconds ?? instance?.playTimeSeconds ?? 0;
  const value = Number(raw);
  return Number.isFinite(value) && value > 0 ? Math.floor(value) : 0;
}

export function totalPlayTimeSeconds(instances: any[] | undefined | null): number {
  if (!Array.isArray(instances)) return 0;
  let total = 0;
  for (const item of instances) {
    total += instancePlayTimeSeconds(item);
  }
  return total;
}

export function formatPlayTime(
  seconds: number,
  options: { withoutDays?: boolean; zeroText?: string } = {},
): string {
  const total = Math.max(0, Math.floor(Number(seconds) || 0));
  if (total === 0) return options.zeroText ?? '未游玩';
  if (total < 60) return '不足 1 分钟';

  const totalMinutes = Math.floor(total / 60);
  const minutes = totalMinutes % 60;
  const totalHours = Math.floor(totalMinutes / 60);

  if (options.withoutDays || totalHours < 24) {
    if (totalHours > 0) {
      return minutes > 0 ? `${totalHours} 小时 ${minutes} 分钟` : `${totalHours} 小时`;
    }
    return `${minutes} 分钟`;
  }

  const days = Math.floor(totalHours / 24);
  const hours = totalHours % 24;
  const parts = [`${days} 天`];
  if (hours > 0) parts.push(`${hours} 小时`);
  if (minutes > 0 && days < 10) parts.push(`${minutes} 分钟`);
  return parts.join(' ');
}

export function formatLastLaunch(value: unknown): string {
  const raw = String(value || '').trim();
  if (!raw) return '';
  const date = new Date(raw);
  if (Number.isNaN(date.getTime())) return raw;
  return date.toLocaleString();
}
