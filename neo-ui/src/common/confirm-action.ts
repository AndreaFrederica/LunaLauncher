// SPDX-License-Identifier: MPL-2.0
let pending = false;

// Browsers return a boolean. Tauri's dialog plugin replaces window.confirm with
// an async function, despite the synchronous DOM type. Only explicit OK counts.
export async function confirmAction(message: string, currentTarget?: () => unknown): Promise<boolean> {
  if (pending) return false;
  const target = currentTarget?.();
  pending = true;
  try {
    return (await window.confirm(message)) === true && currentTarget?.() === target;
  } catch (error) {
    console.warn('Confirmation dialog failed', error);
    return false;
  } finally {
    pending = false;
  }
}
