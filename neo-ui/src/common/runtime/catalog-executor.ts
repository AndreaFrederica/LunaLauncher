// SPDX-License-Identifier: MPL-2.0
// Page queries and independent task controls must not take or clear the foreground lock.
const backgroundOperations = new Set([
  'account.list', 'account.preset.list', 'account.skin.list',
  'api.describe',
  'appearance.catalog',
  'aria2.cancel', 'aria2.clear-finished', 'aria2.downloads',
  'authentication.helper.status',
  'component.catalog', 'component.versions',
  'desktop.open-path', 'desktop.open-url',
  'download.diagnostics',
  'event.poll', 'event.unsubscribe',
  'instance-store.list',
  'instance.component.read-json', 'instance.components.list', 'instance.console.subscribe',
  'instance.export-files', 'instance.folder-path', 'instance.icon', 'instance.icon-library', 'instance.info',
  'instance.lifecycle.subscribe', 'instance.list', 'instance.log.list', 'instance.log.read',
  'instance.managed-pack.changelog', 'instance.managed-pack.info', 'instance.managed-pack.versions',
  'instance.open-folder', 'instance.screenshot.list', 'instance.screenshot.read', 'instance.servers.read',
  'instance.world.list',
  'java.refresh', 'java.versions',
  'language.list', 'language.neo.index', 'language.neo.pack',
  'launcher.cache.entries', 'launcher.cache.status', 'launcher.news', 'launcher.update.backups',
  'launcher.update.releases', 'launcher.update.status',
  'local.yggdrasil.status',
  'modpack.ftb-local.list', 'modpack.versions',
  'multiplayer.backends', 'multiplayer.log', 'multiplayer.log.subscribe', 'multiplayer.status',
  'neo.task.cancel', 'neo.task.list', 'neo.task.respond', 'neo.task.start', 'neo.task.status',
  'network.proxy.get',
  'resource.icon', 'resource.inspect', 'resource.library-patches', 'resource.list', 'resource.mirrors',
  'resource.project', 'resource.providers', 'resource.search', 'resource.search.v2', 'resource.versions',
  'runtime.info', 'runtime.memory', 'runtime.memory.subscribe',
  'scheduler.status',
  'server.distribution.catalog', 'server.distribution.versions', 'server.eula.read', 'server.list.read',
  'server.ping', 'server.properties.read', 'server.yaml.read',
  'settings.get', 'settings.list',
  'special.loader.versions',
  'startup.data-location', 'startup.status',
  'sync.profile.plan',
  'task.cancel', 'task.list', 'task.status',
  'vanilla-instance.list',
  'yggdrasil.cache.entries', 'yggdrasil.cache.status',
]);

export function isBackgroundOperation(operation: string) {
  return backgroundOperations.has(operation);
}

// Windows that permit overlapping actions must keep their controls disabled
// until the last foreground action settles, regardless of completion order.
export function createBusyTracker(busy: { value: boolean }) {
  let active = 0;
  return (operation: string) => {
    if (isBackgroundOperation(operation)) return () => {};
    active++;
    busy.value = true;
    return () => { busy.value = --active > 0; };
  };
}

type Execute = (operation: string, parameters: Record<string, unknown>) => Promise<any>;

export function createCatalogExecutor(
  call: Execute,
  busy: { value: boolean },
  busyError: (op: string) => Error,
  finish: (op: string) => void,
) {
  return async (op: string, parameters: Record<string, unknown> = {}) => {
    if (isBackgroundOperation(op)) return call(op, parameters);
    if (busy.value) throw busyError(op);
    busy.value = true;
    try {
      return await call(op, parameters);
    } finally {
      busy.value = false;
      finish(op);
    }
  };
}
