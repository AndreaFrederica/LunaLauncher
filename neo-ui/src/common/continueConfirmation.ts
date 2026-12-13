import { computed, ref, watch } from 'vue';

// The launcher sends binary confirmations as a select request with these two choices.
export function isContinueConfirmation(choices?: readonly unknown[] | null): boolean {
  return choices?.length === 2 && choices[0] === 'Cancel' && choices[1] === 'Continue';
}

export type PackReviewContext = {
  type?: string;
  fileCount?: number;
  files?: string[];
  truncated?: boolean;
};

type ConfirmationRequest = {
  interactionId: string;
  type?: string;
  context?: PackReviewContext;
  choices?: readonly unknown[];
};

// Task polling replaces objects every 800 ms. Only a new interaction or closing
// the dialog should invalidate consent, not a fresh snapshot of the same prompt.
export function usePackReview(request: () => ConfirmationRequest | null | undefined, taskId: () => string | undefined) {
  const review = computed(() => {
    const input = request();
    if (!input || !isContinueConfirmation(input.choices)) return null;
    // Legacy events merge context into the top-level request as well.
    const context = input.context ?? input;
    return context.type === 'untrusted-pack' ? context as PackReviewContext : null;
  });
  const key = computed(() => review.value ? JSON.stringify([taskId(), request()?.interactionId]) : null);
  const seconds = ref(0);
  const checked = ref(false);
  watch(key, (id, _, onCleanup) => {
    checked.value = false;
    seconds.value = id ? 3 : 0;
    if (!id) return;
    const timer = setInterval(() => {
      if (--seconds.value === 0) clearInterval(timer);
    }, 1000);
    onCleanup(() => clearInterval(timer));
  }, { immediate: true, flush: 'sync' });

  const trusted = computed({
    get: () => checked.value,
    set: (value: boolean) => { checked.value = !!review.value && seconds.value === 0 && value; },
  });
  const blocked = computed(() => !!review.value && (seconds.value > 0 || !trusted.value));
  function allows(value: unknown) {
    return !review.value || value === 0 || (value === 1 && !blocked.value);
  }
  return { review, key, seconds, trusted, blocked, allows };
}
