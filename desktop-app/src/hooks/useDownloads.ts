import { useEffect, useRef } from 'react';
import { useQuery, useQueryClient } from '@tanstack/react-query';
import { getModelDownloads, type ModelDownload } from '../lib/api';

export const isOpen = ({ state }: ModelDownload): boolean => state !== 'done' && state !== 'failed';

/** Downloads of the server. Files that are complete appear in the folder at once. */
export const useDownloads = (enabled = true) => {
  const queryClient = useQueryClient();
  const query = useQuery({
    queryKey: ['modelDownloads'], queryFn: getModelDownloads, enabled, retry: false,
    refetchInterval: (state) => (state.state.data?.downloads.some(isOpen) ? 1000 : 10000),
  });
  const done = query.data?.downloads.filter(({ state }) => state === 'done').length;
  const before = useRef(done);
  useEffect(() => {
    if (before.current !== undefined && done !== undefined && done > before.current) void queryClient.invalidateQueries({ queryKey: ['folderScan'] });
    before.current = done;
  }, [done, queryClient]);
  return query;
};
