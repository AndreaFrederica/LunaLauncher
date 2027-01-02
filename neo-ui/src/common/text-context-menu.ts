// SPDX-License-Identifier: MPL-2.0

// Leave clipboard permissions, read-only fields and password handling to the WebView.
export function isTextContextMenu(event: MouseEvent): boolean {
  const target = event.composedPath()[0];
  if (!(target instanceof Element)) return false;
  if (target instanceof HTMLInputElement) {
    return !target.matches(':disabled') && /^(text|search|url|tel|email|password|number)$/.test(target.type);
  }
  if (target instanceof HTMLTextAreaElement) return !target.matches(':disabled');
  if (target instanceof HTMLElement && target.isContentEditable) return true;

  // A selection elsewhere must not unlock the page menu on empty space.
  const selection = target.ownerDocument.getSelection();
  if (!selection || selection.isCollapsed || !selection.containsNode(target, true)) return false;
  for (let i = 0; i < selection.rangeCount; i++) {
    for (const rect of selection.getRangeAt(i).getClientRects()) {
      if (event.clientX >= rect.left && event.clientX <= rect.right &&
          event.clientY >= rect.top && event.clientY <= rect.bottom) return true;
    }
  }
  return false;
}
