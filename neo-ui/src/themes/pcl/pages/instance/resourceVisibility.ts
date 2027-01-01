// SPDX-License-Identifier: MPL-2.0
export function resourceVisibility(version: string, loader: string, components: { id?: string; uid?: string; enabled?: boolean }[], kinds: string[]) {
  const installed = new Set(kinds);
  const ids = [loader, ...components.filter(c => c.enabled !== false).map(c => c.uid || c.id || '')].join(' ').toLowerCase();
  const match = /^(\d+)\.(\d+)(?:\.\d+)?(?:$|[-+ ])/.exec(version);
  // Keep both choices available for unknown versions and snapshots.
  const modern = (minor: number) => !match || Number(match[1]) > 1 || (match[1] === '1' && Number(match[2]) >= minor);
  const legacy = !match || !modern(6);
  const forge = /(?:^| )(?:net\.minecraftforge|forge)(?: |$)/.test(ids);
  const modded = !loader || !/^(vanilla|none)$/i.test(loader) || /forge|fabric|quilt|cleanroom|outlands|liteloader|fishmodloader|nilloader/.test(ids);
  const supported: Record<string, boolean> = {
    mods: modded,
    coremods: legacy && forge,
    nilmods: /nil-?loader/.test(ids),
    resourcepacks: modern(6),
    texturepacks: legacy,
    datapacks: modern(13),
    shaderpacks: /optifine|iris|oculus|angelica|shadersmod/.test(ids),
  };
  return (id: string) => installed.has(id) || (supported[id] ?? true);
}
