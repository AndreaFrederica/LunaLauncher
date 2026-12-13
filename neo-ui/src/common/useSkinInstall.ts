import { computed, ref, watch, type Ref } from 'vue';
import { useI18n } from 'vue-i18n';

type SkinSource = 'path' | 'url' | 'username';

export function useSkinInstall(selected: Ref<string>) {
  const { t } = useI18n();
  const skinSource = ref<SkinSource>('path');
  const skinInput = ref('');
  const importing = ref(false);
  const skinOptions = computed(() => [
    { value: 'path', label: t('account.skinPath') },
    { value: 'url', label: t('skinLibrary.url') },
    { value: 'username', label: t('skinLibrary.username') },
  ]);
  const skinHint = computed(() => ({
    path: 'D:\\skins\\skin.png', url: 'https://example.com/skin.png', username: t('skinLibrary.username'),
  })[skinSource.value]);

  // Never reuse a local path as a remote lookup, or carry a draft to another account.
  function clearSkinInput() { skinInput.value = ''; }
  watch([selected, skinSource], clearSkinInput, { flush: 'sync' });
  const skinParams = computed(() => {
    const account = selected.value.trim();
    const value = skinInput.value.trim();
    if (!account || !value) return null;
    return { account, [skinSource.value]: value };
  });
  return { skinSource, skinOptions, skinInput, skinHint, skinParams, importing, clearSkinInput };
}
