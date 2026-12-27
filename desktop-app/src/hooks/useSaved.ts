import { useEffect, useState } from 'react';

const read = <T,>(key: string): T[] => {
  try {
    const value: unknown = JSON.parse(localStorage.getItem(key) ?? '[]');
    return Array.isArray(value) ? value : [];
  } catch {
    return [];
  }
};

/** Saves the list, newest first. Browsers allow about 5 MB, so the oldest entries give way. */
export const saveList = (key: string, list: unknown[]): void => {
  for (let keep = list.length; keep >= 0; keep = keep > 1 ? Math.floor(keep / 2) : keep - 1) {
    try {
      localStorage.setItem(key, JSON.stringify(list.slice(0, keep)));
      return;
    } catch {
      // Too large
    }
  }
};

/** A list that this browser keeps */
export function useSaved<T>(key: string, stored: (list: T[]) => unknown[] = (list) => list) {
  const [list, setList] = useState<T[]>(() => read<T>(key));
  useEffect(() => { saveList(key, stored(list)); }, [key, list, stored]);
  return [list, setList] as const;
}
