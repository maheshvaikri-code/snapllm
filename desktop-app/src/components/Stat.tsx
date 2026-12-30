import { compactNumber } from '../lib/usage';
import { Card } from './ui';

/** One number with its name; a word stands for a value that does not exist yet */
export default function Stat({ label, value, note }: { label: string; value: number | string; note?: string }) {
  return (
    <Card className="p-4">
      <p className="text-sm text-surface-500">{label}</p>
      <p className="text-2xl font-semibold [overflow-wrap:anywhere] text-surface-900 dark:text-white" title={typeof value === 'number' ? value.toLocaleString() : undefined}>
        {typeof value === 'number' ? compactNumber(value) : value}
      </p>
      {note && <p className="text-xs text-surface-500 mt-1">{note}</p>}
    </Card>
  );
}
