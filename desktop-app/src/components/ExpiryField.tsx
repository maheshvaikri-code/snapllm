// Chooses when an API key ends

import { expiryOf, isExpiryValid, type ExpiryChoice, type ExpiryDraft } from '../lib/keyAccess';
import { Input, Select } from './ui';

export default function ExpiryField({ draft, onChange, current, now }: {
  draft: ExpiryDraft;
  onChange: (draft: ExpiryDraft) => void;
  /** The end that the key has now, null for none. Left out for a new key, or one that has expired */
  current?: number | null;
  now: number;
}) {
  const day = (time: number) => new Date(time * 1000).toLocaleDateString(undefined, { dateStyle: 'medium' });
  const options: Array<{ value: ExpiryChoice; label: string }> = [
    ...(current === undefined ? [] : [{ value: 'keep' as const, label: current ? `On ${day(current)}, as now` : 'Never, as now' }]),
    ...(current === null ? [] : [{ value: 'never' as const, label: 'Never' }]),
    { value: '7', label: 'In 7 days' },
    { value: '30', label: 'In 30 days' },
    { value: '90', label: 'In 90 days' },
    { value: '365', label: 'In a year' },
    { value: 'date', label: 'On a date…' },
  ];
  const end = expiryOf(draft, now);
  return (
    <div className="space-y-2">
      <Select
        label="Expires"
        options={options}
        value={draft.choice}
        onChange={(event) => onChange({ ...draft, choice: event.target.value as ExpiryChoice })}
        hint={end && draft.choice !== 'date' ? `The last day is ${day(end)}.` : 'Programs that use the key are refused after that.'}
      />
      {draft.choice === 'date' && (
        <Input
          type="date"
          label="Last day"
          value={draft.date}
          onChange={(event) => onChange({ ...draft, date: event.target.value })}
          error={draft.date && !isExpiryValid(draft, now) ? 'Choose today or a later day' : undefined}
        />
      )}
    </div>
  );
}
