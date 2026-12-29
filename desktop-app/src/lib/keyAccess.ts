// When and from where an API key works

const DAY = 86400;

/** Choices for the end of a key. "keep" is the end it already has */
export type ExpiryChoice = 'keep' | 'never' | '7' | '30' | '90' | '365' | 'date';

export interface ExpiryDraft {
  choice: ExpiryChoice;
  /** From a date field: YYYY-MM-DD */
  date: string;
}

/** The end of this day in the time zone of the user, as Unix time */
export const endOfDay = (date: string): number | null => {
  const parts = /^(\d{4})-(\d{2})-(\d{2})$/.exec(date);
  if (!parts) return null;
  const [year, month, day] = parts.slice(1).map(Number);
  const end = new Date(year, month - 1, day, 23, 59, 59);
  return end.getMonth() === month - 1 ? Math.floor(end.getTime() / 1000) : null;
};

/** Unix time, null for no end, or undefined if nothing changes */
export const expiryOf = ({ choice, date }: ExpiryDraft, now: number): number | null | undefined => {
  if (choice === 'keep') return undefined;
  if (choice === 'never') return null;
  return choice === 'date' ? endOfDay(date) ?? undefined : now + Number(choice) * DAY;
};

export const isExpiryValid = (draft: ExpiryDraft, now: number): boolean =>
  draft.choice !== 'date' || (endOfDay(draft.date) ?? 0) > now;

const amount = (count: number, unit: string) => `${count} ${unit}${count === 1 ? '' : 's'}`;

/** "5 days", "3 hours" or "1 minute", never longer than it is */
export const timeLeft = (until: number, now: number): string => {
  const seconds = Math.max(until - now, 0);
  if (seconds >= 2 * DAY) return amount(Math.floor(seconds / DAY), 'day');
  if (seconds >= 2 * 3600) return amount(Math.floor(seconds / 3600), 'hour');
  return seconds < 60 ? 'less than a minute' : amount(Math.floor(seconds / 60), 'minute');
};

/** Addresses from a text with one on each line, or with commas */
export const networksOf = (text: string): string[] => [...new Set(text.split(/[\s,;]+/).filter(Boolean))];

export interface NetworksDraft {
  everywhere: boolean;
  text: string;
}

export const networksDraft = (networks: string[] = []): NetworksDraft =>
  ({ everywhere: networks.length === 0, text: networks.join('\n') });

export const chosenFrom = ({ everywhere, text }: NetworksDraft): string[] => (everywhere ? [] : networksOf(text));

/** An empty list would mean everywhere, which was not chosen */
export const areNetworksValid = (draft: NetworksDraft): boolean => draft.everywhere || chosenFrom(draft).length > 0;

/** What nobody changes is not sent, since somebody else may have changed it meanwhile */
export const expiryDraft = (key: { expired?: boolean } | null): ExpiryDraft =>
  ({ choice: key && !key.expired ? 'keep' : 'never', date: '' });

/** Whether a key soon needs attention */
export const expiresSoon = (end: number, now: number): boolean => end - now <= 7 * DAY;
