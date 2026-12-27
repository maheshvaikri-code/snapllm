import { useEffect, useRef } from 'react';

const FOCUSABLE = 'a[href], button:not([disabled]), input:not([disabled]):not([type="hidden"]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])';

/**
 * Keeps the keyboard inside an open dialog, and returns it to where it was afterwards.
 * Put the ref on the dialog, which needs `tabIndex={-1}`.
 */
export function useDialogFocus<T extends HTMLElement>(isOpen: boolean) {
  const ref = useRef<T>(null);
  const open = useRef(false);
  // Remembered before the dialog is there, because a field with autoFocus takes the focus at once
  const opener = useRef<Element | null>(null);
  if (isOpen && !open.current) opener.current = document.activeElement;

  useEffect(() => {
    const dialog = ref.current;
    if (!isOpen || !dialog) return;
    open.current = true;
    if (!dialog.contains(document.activeElement)) dialog.focus();

    const keepInside = (event: KeyboardEvent) => {
      if (event.key !== 'Tab') return;
      const items = [...dialog.querySelectorAll<HTMLElement>(FOCUSABLE)].filter((item) => item.getClientRects().length > 0 && item.tabIndex >= 0);
      const first = items[0];
      const last = items[items.length - 1];
      const current = document.activeElement;
      if (!first) event.preventDefault();
      else if (event.shiftKey ? current === first || current === dialog : current === last) {
        event.preventDefault();
        (event.shiftKey ? last : first).focus();
      }
    };
    dialog.addEventListener('keydown', keepInside);
    return () => {
      dialog.removeEventListener('keydown', keepInside);
      open.current = false;
      // Later, because React's strict mode closes and opens it once more
      setTimeout(() => { if (!open.current && opener.current instanceof HTMLElement) opener.current.focus(); });
    };
  }, [isOpen]);

  return ref;
}
