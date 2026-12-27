import type { ReactNode } from 'react';
import { Link } from 'react-router-dom';
import { Boxes } from 'lucide-react';
import { canOpen, useMe } from '../lib/roles';
import { Card } from './ui';

/** Says what is missing before a page can be used, and where to get it */
export default function NeedsModel({ title, children }: { title: string; children: ReactNode }) {
  const mayLoad = canOpen(useMe()?.role, '/models');
  return (
    <Card className="p-6 flex flex-wrap items-center gap-4">
      <Boxes className="w-6 h-6 shrink-0 text-brand-600 dark:text-brand-400" aria-hidden />
      <div className="flex-1 min-w-[14rem]">
        <h2 className="font-semibold text-surface-900 dark:text-white">{title}</h2>
        <p className="text-sm text-surface-600 dark:text-surface-300">
          {children}{!mayLoad && ' Ask an admin or operator of this server to load it.'}
        </p>
      </div>
      {mayLoad && <Link to="/models" className="btn btn-primary btn-md">Open models</Link>}
    </Card>
  );
}
