// SPDX-License-Identifier: MPL-2.0
import { shallowReactive, watch } from 'vue';

// A page mounts on its first visit. Subsequent switches use v-show so local
// drafts, scroll positions and ongoing jobs survive navigation.
export function useVisitedPages(page: () => string) {
  const visited = shallowReactive(new Set<string>());
  watch(page, value => visited.add(value), { immediate: true });
  return visited;
}
