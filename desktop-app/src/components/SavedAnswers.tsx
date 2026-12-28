// What saved answers did since the server started

import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Trash2 } from 'lucide-react';
import { clearSavedReplies, getSavedReplies, handleApiError } from '../lib/api';
import { Alert, Button } from './ui';

const count = (value: number) => value.toLocaleString('en-US');
const size = (bytes: number) => (bytes < 1024 * 1024 ? `${Math.ceil(bytes / 1024)} KB` : `${(bytes / 1024 / 1024).toFixed(1)} MB`);

export default function SavedAnswers() {
  const queryClient = useQueryClient();
  const { data } = useQuery({ queryKey: ['saved-replies'], queryFn: getSavedReplies, refetchInterval: 5000, retry: false });
  const clear = useMutation({
    mutationFn: clearSavedReplies,
    onSuccess: () => queryClient.invalidateQueries({ queryKey: ['saved-replies'] }),
  });
  if (!data) return null;

  const asked = data.hits + data.misses;
  const numbers: [string, string][] = [
    ['Reused', asked > 0 ? `${count(data.hits)} of ${count(asked)} requests` : 'No requests yet'],
    ['Tokens saved', count(data.saved_tokens)],
    ['Cloud costs saved', `$${data.saved_cost.toFixed(data.saved_cost > 0 && data.saved_cost < 1 ? 4 : 2)}`],
    ['In memory', `${count(data.replies)} ${data.replies === 1 ? 'answer' : 'answers'}, ${size(data.bytes)}`],
  ];
  return (
    <div className="border-t border-surface-200 dark:border-surface-700 pt-4 space-y-3">
      <p className="text-sm text-surface-500">Since the server started</p>
      <dl className="grid grid-cols-2 lg:grid-cols-4 gap-4">
        {numbers.map(([label, value]) => (
          <div key={label}>
            <dt className="text-xs text-surface-500">{label}</dt>
            <dd className="text-sm font-medium text-surface-900 dark:text-white">{value}</dd>
          </div>
        ))}
      </dl>
      {clear.error && <Alert variant="error">{handleApiError(clear.error)}</Alert>}
      <Button variant="secondary" size="sm" disabled={data.replies === 0 || clear.isPending} onClick={() => clear.mutate()}>
        <Trash2 className="w-4 h-4" />
        Delete saved answers
      </Button>
    </div>
  );
}
