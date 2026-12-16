// runtime.info is a snapshot taken before the user may have added or removed an owner.
// Match AccountList::canAddOfflineAccount using live accounts for normal builds.
export function canAddOfflineAccount(
  runtime: { developerBuild?: boolean; offlineAccountAllowed?: boolean },
  accounts: readonly { ownsMinecraft?: boolean }[],
): boolean {
  if (runtime?.developerBuild) return runtime.offlineAccountAllowed === true;
  return accounts.some(account => account?.ownsMinecraft === true);
}
