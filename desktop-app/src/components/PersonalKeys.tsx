// The keys that people made for themselves, as an admin sees them

import { useState } from 'react';
import { Trash2 } from 'lucide-react';
import type { NamedApiKey } from '../lib/api';
import { timeLeft } from '../lib/keyAccess';
import { Badge, Button, Card, IconButton, Toggle } from './ui';

const SHOWN = 50;

export default function PersonalKeys({ keys, now, disabled, onToggle, onDelete }: {
  keys: NamedApiKey[];
  now: number;
  disabled: boolean;
  onToggle: (key: NamedApiKey, enabled: boolean) => void;
  onDelete: (key: NamedApiKey) => void;
}) {
  const [all, setAll] = useState(false);
  const sorted = [...keys].sort((a, b) => ownerOf(a).localeCompare(ownerOf(b)) || a.name.localeCompare(b.name));
  return (
    <Card className="p-6 space-y-4">
      <div>
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Personal keys</h2>
        <p className="text-surface-500">
          Made by people who sign in. They count towards the limits of their owner.
        </p>
      </div>
      <div tabIndex={0} role="region" aria-label="Personal keys" className="overflow-x-auto">
        <table className="w-full text-sm text-left">
          <thead className="text-surface-500 border-b border-surface-200 dark:border-surface-700">
            <tr>
              {['Owner', 'Key', 'Last used', 'On', 'Delete'].map((title) => (
                <th key={title} scope="col" className="py-2 pr-4 font-medium whitespace-nowrap">{title}</th>
              ))}
            </tr>
          </thead>
          <tbody className="divide-y divide-surface-100 dark:divide-surface-800">
            {(all ? sorted : sorted.slice(0, SHOWN)).map((key) => {
              const label = `${key.name} of ${ownerOf(key)}`;
              return (
                <tr key={key.id} className="text-surface-900 dark:text-surface-100">
                  <td className="py-3 pr-4 break-all">{ownerOf(key)}</td>
                  <td className="py-3 pr-4">
                    <span className="break-words">{key.name}</span>{' '}
                    {key.expired && <Badge variant="error">Expired</Badge>}
                    <span className="block text-surface-500">
                      <span className="font-mono">…{key.hint}</span>
                      {key.expires_at && !key.expired && ` · expires in ${timeLeft(key.expires_at, now)}`}
                    </span>
                  </td>
                  <td className="py-3 pr-4 whitespace-nowrap">
                    {key.last_used_at ? new Date(key.last_used_at * 1000).toLocaleString() : 'Not yet'}
                  </td>
                  <td className="py-3 pr-4">
                    <Toggle checked={key.enabled} onChange={(enabled) => onToggle(key, enabled)} disabled={disabled} ariaLabel={`${label} is on`} />
                  </td>
                  <td className="py-3">
                    <IconButton icon={<Trash2 className="w-4 h-4" />} label={`Delete ${label}`} onClick={() => onDelete(key)} />
                  </td>
                </tr>
              );
            })}
          </tbody>
        </table>
      </div>
      {!all && sorted.length > SHOWN && (
        <Button variant="secondary" size="sm" onClick={() => setAll(true)}>Show all {sorted.length.toLocaleString()}</Button>
      )}
    </Card>
  );
}

const ownerOf = (key: NamedApiKey): string => key.owner_name || key.owner || '';
