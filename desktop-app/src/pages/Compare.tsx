// ============================================================================
// SnapLLM - A/B Compare
// The same question to several models, and which answer was best
// ============================================================================

import { useMemo, useState } from 'react';
import { Link } from 'react-router-dom';
import { Check, Copy, GitCompare, ThumbsUp, Trash2 } from 'lucide-react';
import { clsx } from 'clsx';
import NeedsModel from '../components/NeedsModel';
import { useModels } from '../hooks/useApi';
import { useSaved } from '../hooks/useSaved';
import { handleApiError, sendChatMessage } from '../lib/api';
import { milliseconds } from '../lib/format';
import { loadedTextModels } from '../lib/modelRouting';
import { filterChainOfThought } from '../utils/chainOfThought';
import { Alert, Badge, Button, Card, IconButton, Spinner, Textarea } from '../components/ui';
import { MarkdownRenderer } from '../components/ui/MarkdownRenderer';

interface Result {
  id: string;
  modelId: string;
  modelName: string;
  response: string;
  loading: boolean;
  error?: string;
  latencyMs: number;
  wordCount?: number;
  vote?: 'winner' | 'loser' | null;
}

interface Round {
  id: string;
  prompt: string;
  results: Result[];
  timestamp: string;
  winnerId?: string;
}

const MOST = 4;

const EXAMPLES = [
  'Explain quantum computing in simple terms',
  'Write a function that reverses a linked list',
  'Write a short story opening about a robot',
  'If 3x + 5 = 20, what is x?',
];

export default function Compare() {
  const { data } = useModels();
  const models = loadedTextModels(data?.models);
  const [selected, setSelected] = useState<string[]>([]);
  const chosen = models.filter((model) => selected.includes(model.id));
  const [prompt, setPrompt] = useState('');
  const [hideThinking, setHideThinking] = useState(true);
  const [asked, setAsked] = useState('');
  const [results, setResults] = useState<Result[]>([]);
  const [rounds, setRounds] = useSaved<Round>('snapllm_comparison_history');
  const [copied, setCopied] = useState<string | null>(null);

  const running = results.some((result) => result.loading);
  const voted = results.some((result) => result.vote === 'winner');

  // How often each model was compared and preferred
  const score = useMemo(() => {
    const totals = new Map<string, { name: string; rounds: number; wins: number }>();
    rounds.forEach((round) => round.results.filter((result) => !result.error).forEach((result) => {
      const entry = totals.get(result.modelId) ?? { name: result.modelName, rounds: 0, wins: 0 };
      entry.rounds += 1;
      if (result.vote === 'winner') entry.wins += 1;
      totals.set(result.modelId, entry);
    }));
    return [...totals.entries()].sort(([, a], [, b]) => b.wins / b.rounds - a.wins / a.rounds || b.rounds - a.rounds);
  }, [rounds]);

  const update = (id: string, changes: Partial<Result>) =>
    setResults((all) => all.map((result) => (result.id === id ? { ...result, ...changes, loading: false } : result)));

  const compare = async () => {
    const question = prompt.trim();
    const started = Date.now();
    const next: Result[] = chosen.map((model) => ({
      id: crypto.randomUUID(), modelId: model.id, modelName: model.name, response: '', loading: true, latencyMs: 0,
    }));
    setAsked(question);
    setResults(next);
    await Promise.all(next.map(async ({ id, modelId }) => {
      try {
        const reply = await sendChatMessage({
          model: modelId, messages: [{ role: 'user', content: question }],
          max_tokens: 1024, temperature: 0.7, top_p: 0.95, repeat_penalty: 1.1,
        });
        const text: string = reply.response || reply.choices?.[0]?.message?.content || '';
        const response = hideThinking ? filterChainOfThought(text) : text;
        update(id, response.trim()
          ? { response, latencyMs: Date.now() - started, wordCount: response.trim().split(/\s+/).length }
          : { error: 'The model gave an empty answer.', latencyMs: Date.now() - started });
      } catch (reason) {
        update(id, { error: handleApiError(reason), latencyMs: Date.now() - started });
      }
    }));
  };

  const vote = (winnerId: string) => {
    const judged = results.map((result): Result => ({
      ...result, vote: result.id === winnerId ? 'winner' : result.error ? null : 'loser',
    }));
    setResults(judged);
    setRounds((all) => [{ id: crypto.randomUUID(), prompt: asked, results: judged, timestamp: new Date().toISOString(), winnerId }, ...all]);
  };

  const copy = async (result: Result) => {
    await navigator.clipboard.writeText(result.response);
    setCopied(result.id);
    setTimeout(() => setCopied(null), 2000);
  };

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">A/B Compare</h1>
        <p className="text-surface-500">Ask several models the same question and choose the better answer.</p>
      </div>

      {data && models.length < 2 && (
        <NeedsModel title={models.length === 1 ? 'Load one more model' : 'Load two models first'}>
          A comparison needs at least two text models{models.length === 1 ? `; ${models[0].name} is already loaded` : ''}.
        </NeedsModel>
      )}

      <Card className="p-6">
        <form className="space-y-4" onSubmit={(event) => { event.preventDefault(); void compare(); }}>
          {models.length > 0 && (
            <fieldset>
              <legend className="text-sm font-medium text-surface-700 dark:text-surface-300 mb-2">Models (2 to {MOST})</legend>
              <div className="flex flex-wrap gap-2">
                {models.map((model) => {
                  const isChosen = chosen.includes(model);
                  return (
                    <label
                      key={model.id}
                      className={clsx(
                        'flex items-center gap-2 px-3 py-2 rounded-lg border cursor-pointer text-sm text-surface-900 dark:text-white',
                        isChosen ? 'border-brand-500 bg-brand-50 dark:bg-brand-900/20' : 'border-surface-300 dark:border-surface-700',
                      )}
                    >
                      <input
                        type="checkbox" checked={isChosen} disabled={!isChosen && chosen.length >= MOST}
                        onChange={() => setSelected(isChosen ? selected.filter((id) => id !== model.id) : [...selected, model.id])}
                      />
                      {model.name}
                    </label>
                  );
                })}
              </div>
            </fieldset>
          )}
          <Textarea label="Question" rows={3} value={prompt} onChange={(event) => setPrompt(event.target.value)} />
          <div className="flex flex-wrap items-center gap-2">
            <span className="text-sm text-surface-600 dark:text-surface-300">Examples:</span>
            {EXAMPLES.map((example) => (
              <Button key={example} type="button" variant="secondary" size="sm" className="!whitespace-normal !h-auto min-h-9 !py-1.5 text-left" onClick={() => setPrompt(example)}>{example}</Button>
            ))}
          </div>
          <div className="flex flex-wrap items-center gap-4">
            <Button type="submit" disabled={chosen.length < 2 || !prompt.trim() || running}>
              <GitCompare className="w-4 h-4" /> {running ? 'Comparing...' : 'Compare'}
            </Button>
            <label className="flex items-center gap-2 text-sm text-surface-700 dark:text-surface-300">
              <input type="checkbox" checked={hideThinking} onChange={() => setHideThinking(!hideThinking)} />
              Show only the answer, not the thinking before it
            </label>
          </div>
        </form>
      </Card>

      {results.length > 0 && (
        <section className="space-y-3" aria-labelledby="answers">
          <h2 id="answers" className="text-lg font-semibold text-surface-900 dark:text-white break-words">{asked}</h2>
          <div className={clsx('grid gap-4 items-start', results.length > 2 ? 'md:grid-cols-2 2xl:grid-cols-4' : 'md:grid-cols-2')}>
            {results.map((result) => (
              <Card key={result.id} className={clsx('p-4 space-y-3 min-w-0', result.vote === 'winner' && 'ring-2 ring-success-500')}>
                <div className="flex items-center gap-2">
                  <h3 className="flex-1 min-w-0 truncate font-semibold text-surface-900 dark:text-white" title={result.modelName}>{result.modelName}</h3>
                  {result.vote === 'winner' && <Badge variant="success">Your choice</Badge>}
                  {result.response && (
                    <IconButton
                      icon={copied === result.id ? <Check className="w-4 h-4" /> : <Copy className="w-4 h-4" />}
                      label={copied === result.id ? 'Copied' : `Copy the answer of ${result.modelName}`} onClick={() => void copy(result)}
                    />
                  )}
                </div>
                {result.loading && <p role="status" className="flex items-center gap-2 text-sm text-surface-500"><Spinner size="sm" /> Answering</p>}
                {result.error && <Alert variant="error">{result.error}</Alert>}
                {result.response && (
                  <>
                    <div className="max-h-96 overflow-y-auto" tabIndex={0} role="region" aria-label={`Answer of ${result.modelName}`}>
                      <MarkdownRenderer content={result.response} />
                    </div>
                    <p className="text-xs text-surface-500">{milliseconds(result.latencyMs)} · {result.wordCount} words</p>
                  </>
                )}
                {!running && !voted && result.response && results.filter((other) => other.response).length > 1 && (
                  <Button variant="secondary" size="sm" onClick={() => vote(result.id)} aria-label={`${result.modelName} is better`}>
                    <ThumbsUp className="w-4 h-4" /> This one is better
                  </Button>
                )}
              </Card>
            ))}
          </div>
          <p className="text-sm text-surface-500">
            The models work at the same time, so each one takes longer than alone. For their usual speed, see <Link to="/" className="text-brand-600 dark:text-brand-400 underline">the dashboard</Link>.
          </p>
        </section>
      )}

      {score.length > 0 && (
        <Card className="p-6">
          <div className="flex flex-wrap items-center justify-between gap-3 mb-2">
            <div>
              <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Your choices so far</h2>
              <p className="text-sm text-surface-500">Kept in this browser.</p>
            </div>
            <Button variant="secondary" size="sm" onClick={() => setRounds([])}><Trash2 className="w-4 h-4" /> Delete all</Button>
          </div>
          <ul className="divide-y divide-surface-200 dark:divide-surface-800 text-sm">
            {score.map(([id, entry]) => (
              <li key={id} className="py-2 flex items-center gap-3">
                <span className="flex-1 min-w-0 truncate text-surface-900 dark:text-white">{entry.name}</span>
                <span className="text-surface-700 dark:text-surface-300">preferred {entry.wins} of {entry.rounds} times</span>
              </li>
            ))}
          </ul>
        </Card>
      )}
    </div>
  );
}
