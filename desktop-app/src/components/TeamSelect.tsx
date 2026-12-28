// Chooses the team of an API key, or of people who sign in

import { useQuery } from '@tanstack/react-query';
import { listTeams } from '../lib/api';
import { Select } from './ui';

export default function TeamSelect({ value, onChange, label, ariaLabel, none = 'No team', hint }: {
  value: string | null;
  onChange: (team: string | null) => void;
  label?: string;
  ariaLabel?: string;
  /** What the choice of no team means here */
  none?: string;
  hint?: string;
}) {
  const { data: teams } = useQuery({ queryKey: ['teams'], queryFn: listTeams });
  const options = (teams ?? []).map(({ id, name }) => ({ value: id, label: name }));
  // Otherwise the list would show another team than the saved one
  if (value && !options.some((option) => option.value === value)) {
    options.push({ value, label: teams ? 'Unknown team' : 'Loading…' });
  }
  return (
    <Select
      label={label}
      aria-label={ariaLabel}
      hint={hint}
      options={[{ value: '', label: none }, ...options]}
      value={value ?? ''}
      onChange={(event) => onChange(event.target.value || null)}
    />
  );
}
