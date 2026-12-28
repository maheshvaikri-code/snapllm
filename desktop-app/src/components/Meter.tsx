// How much of a limit is used

import { clsx } from 'clsx';
import { compactNumber, dollars } from '../lib/usage';

/** A limit of 0 means that there is none */
export default function Meter({ label, used, limit, money }: { label: string; used: number; limit: number; money?: boolean }) {
  const show = money ? dollars : compactNumber;
  const share = limit > 0 ? Math.min(used / limit, 1) : 0;
  const full = limit > 0 && used >= limit;
  return (
    <div>
      <div className="flex justify-between text-sm">
        <span className="text-surface-500">{label}</span>
        <span className="text-surface-900 dark:text-surface-100" title={money ? undefined : `${used.toLocaleString()} tokens`}>
          {show(used)}
          {limit > 0 ? ` of ${show(limit)}` : ''}
          {full && <strong className="font-medium"> · limit reached</strong>}
        </span>
      </div>
      {limit > 0 && (
        <div className={clsx(
          'h-2 mt-1.5 rounded-full overflow-hidden',
          full ? 'bg-error-100 dark:bg-error-900/40'
            : share >= 0.8 ? 'bg-warning-100 dark:bg-warning-900/40' : 'bg-brand-100 dark:bg-brand-900/40',
        )}>
          <div
            className={clsx(
              'h-full rounded-full',
              full ? 'bg-error-500' : share >= 0.8 ? 'bg-warning-500' : 'bg-brand-500',
            )}
            style={{ width: `${share * 100}%` }}
          />
        </div>
      )}
    </div>
  );
}
