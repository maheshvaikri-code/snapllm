import { useQuery } from '@tanstack/react-query';
import { getConfig } from '../lib/api';
import { useMe } from '../lib/roles';
import { useMetricsStore } from '../store';
import { Alert } from './ui';

const LOST = {
  settings: 'Keys and settings are lost when SnapLLM stops.',
  data: 'Documents, contexts and batches are not kept.',
};

/** Shown on every page while the server has no right to write into its folders */
export default function FolderAccess() {
  const isConnected = useMetricsStore((state) => state.isConnected);
  const me = useMe();
  const mayRead = me === undefined || me.role === 'admin' || me.role === 'operator';
  const { data: folders } = useQuery({
    queryKey: ['config'], queryFn: getConfig, enabled: isConnected && mayRead, select: (config) => config.cannot_write,
  });
  if (!isConnected || !mayRead || !folders?.length) return null;

  const user = folders[0].user;
  return (
    <Alert variant="warning" title="SnapLLM cannot save everything" className="mb-6">
      <ul className="space-y-1">
        {folders.map(({ what, path }) => (
          <li key={what}>{LOST[what]} SnapLLM cannot write to <code className="font-mono break-all">{path}</code>.</li>
        ))}
      </ul>
      <p className="mt-2">
        Allow {user === null ? 'SnapLLM' : `user ${user}`} to write there, then restart SnapLLM.
        {' '}With Docker, change the folder on your computer that is mounted there.
      </p>
    </Alert>
  );
}
