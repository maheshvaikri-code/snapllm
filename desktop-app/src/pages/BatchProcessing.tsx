// ============================================================================
// SnapLLM - Batch Processing
// Many questions in one go
// ============================================================================

import { useRef, useState } from 'react';
import { useMutation } from '@tanstack/react-query';
import { Check, Copy, Download, Play, Plus, Trash2, Upload } from 'lucide-react';
import BackgroundBatches from '../components/BackgroundBatches';
import NeedsModel from '../components/NeedsModel';
import { useModels } from '../hooks/useApi';
import { generateBatch, handleApiError } from '../lib/api';
import { addResults, MOST_PROMPTS, newEntry, parseBatchFile } from '../lib/batch';
import { milliseconds } from '../lib/format';
import { localTextModels, resolveLoadedModelId } from '../lib/modelRouting';
import { Alert, Button, Card, IconButton, Select, Slider, Spinner, Textarea } from '../components/ui';
import { MarkdownRenderer } from '../components/ui/MarkdownRenderer';

const TASKS = [
  { label: 'Summarize', prompt: 'Summarize the following text concisely:' },
  { label: 'Translate to English', prompt: 'Translate the following text to English:' },
  { label: 'Extract facts', prompt: 'List the key facts in the following text:' },
  { label: 'Classify the mood', prompt: 'Is the following text positive, negative or neutral? Answer with one word:' },
];

export default function BatchProcessing() {
  const { data } = useModels();
  const models = localTextModels(data?.models);
  const [chosenModel, setChosenModel] = useState('');
  const modelId = resolveLoadedModelId(chosenModel, models);

  const [entries, setEntries] = useState([newEntry()]);
  const [instruction, setInstruction] = useState('');
  const [maxTokens, setMaxTokens] = useState(256);
  const [temperature, setTemperature] = useState(0.7);
  const [fileProblem, setFileProblem] = useState<string | null>(null);
  const [copied, setCopied] = useState<string | null>(null);
  const fileInput = useRef<HTMLInputElement>(null);

  const ready = entries.filter((entry) => entry.prompt.trim());
  const answered = entries.filter((entry) => entry.result !== undefined);

  const run = useMutation({
    mutationFn: async () => {
      setEntries((all) => all.map(({ id, prompt, systemPrompt }) => ({ id, prompt, systemPrompt })));
      const settings = { max_tokens: maxTokens, temperature };
      const { results } = await generateBatch({
        model: modelId,
        ...settings,
        items: ready.map(({ prompt, systemPrompt }) => {
          const system = systemPrompt || instruction.trim();
          return system
            ? { messages: [{ role: 'system' as const, content: system }, { role: 'user' as const, content: prompt }], ...settings }
            : { prompt, ...settings };
        }),
      });
      return { sent: ready.map(({ id }) => id), results };
    },
    onSuccess: ({ sent, results }) => setEntries((all) => addResults(all, sent, results)),
  });

  // An old answer does not belong to a changed prompt
  const change = (id: string, prompt: string) =>
    setEntries((all) => all.map((entry) => (entry.id === id ? { id, prompt, systemPrompt: entry.systemPrompt } : entry)));

  const copy = async (id: string, text: string) => {
    await navigator.clipboard.writeText(text);
    setCopied(id);
    setTimeout(() => setCopied(null), 2000);
  };

  const download = () => {
    const rows = answered.map(({ prompt, systemPrompt, result, tokens, ms }) => ({
      prompt, system_prompt: systemPrompt || instruction.trim() || undefined, result, tokens_generated: tokens, latency_ms: ms,
    }));
    const url = URL.createObjectURL(new Blob([JSON.stringify(rows, null, 2)], { type: 'application/json' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = `batch-results-${new Date().toISOString().slice(0, 10)}.json`;
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  };

  const openFile = async (file: File | undefined) => {
    if (!file) return;
    try {
      setEntries(parseBatchFile(await file.text()));
      setFileProblem(null);
    } catch (reason) {
      setFileProblem((reason as Error).message);
    }
  };

  return (
    <div className="space-y-6">
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div>
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Batch Processing</h1>
          <p className="text-surface-500">Send up to {MOST_PROMPTS} prompts at once and collect the answers. For more, <a href="#large-files" className="text-brand-600 dark:text-brand-400 underline">use a file</a>.</p>
        </div>
        <div className="flex flex-wrap gap-2">
          <input
            ref={fileInput} type="file" accept="application/json,.json" className="hidden" aria-label="File with prompts"
            onChange={(event) => { void openFile(event.target.files?.[0]); event.target.value = ''; }}
          />
          <Button variant="secondary" onClick={() => fileInput.current?.click()} title='A JSON file such as [{"prompt": "..."}]'>
            <Upload className="w-4 h-4" /> Open prompts from a file
          </Button>
          {answered.length > 0 && (
            <Button variant="secondary" onClick={download}><Download className="w-4 h-4" /> Download answers</Button>
          )}
        </div>
      </div>

      {data && models.length === 0 && (
        <NeedsModel title="Load a text model first">Batches run on a model that is loaded on this computer.</NeedsModel>
      )}
      {fileProblem && <Alert variant="error">{fileProblem}</Alert>}

      <Card className="p-6 space-y-4">
        <Textarea
          label="Instruction for all prompts (optional)" rows={2} value={instruction}
          onChange={(event) => setInstruction(event.target.value)} placeholder="Answer in one sentence."
        />
        <div className="flex flex-wrap items-center gap-2">
          <span className="text-sm text-surface-600 dark:text-surface-300">Common tasks:</span>
          {TASKS.map((task) => (
            <Button key={task.label} variant="secondary" size="sm" onClick={() => setInstruction(task.prompt)}>{task.label}</Button>
          ))}
        </div>
        {models.length > 1 && (
          <Select
            label="Model" value={modelId} onChange={(event) => setChosenModel(event.target.value)}
            options={[{ value: '', label: 'Choose a model' }, ...models.map((model) => ({ value: model.id, label: model.name }))]}
          />
        )}
        <details>
          <summary className="cursor-pointer text-sm font-medium text-surface-700 dark:text-surface-300">More settings</summary>
          <div className="grid sm:grid-cols-2 gap-6 mt-4">
            <Slider label="Longest answer, in tokens" min={64} max={2048} step={64} value={maxTokens} onChange={setMaxTokens} />
            <Slider label="Creativity (low keeps to the facts)" min={0} max={2} step={0.1} value={temperature} onChange={setTemperature} />
          </div>
        </details>
      </Card>

      <ol className="space-y-3">
        {entries.map((entry, index) => (
          <li key={entry.id}>
            <Card className="p-4 space-y-3">
              <div className="flex items-start gap-2">
                <div className="flex-1">
                  <Textarea
                    label={`Prompt ${index + 1}`} rows={2} value={entry.prompt} disabled={run.isPending}
                    onChange={(event) => change(entry.id, event.target.value)}
                  />
                </div>
                {entries.length > 1 && (
                  <IconButton
                    icon={<Trash2 className="w-4 h-4" />} label={`Remove prompt ${index + 1}`} disabled={run.isPending}
                    onClick={() => setEntries((all) => all.filter(({ id }) => id !== entry.id))}
                  />
                )}
              </div>
              {entry.systemPrompt && <p className="text-xs text-surface-500">Own instruction from the file: {entry.systemPrompt}</p>}
              {entry.error && <Alert variant="error">{entry.error}</Alert>}
              {entry.result !== undefined && (
                <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800">
                  <div className="flex items-center justify-between text-xs text-surface-600 dark:text-surface-300">
                    <span>Answer{entry.tokens ? ` · ${entry.tokens} tokens` : ''}{entry.ms ? ` · ${milliseconds(entry.ms)}` : ''}</span>
                    <IconButton
                      icon={copied === entry.id ? <Check className="w-4 h-4" /> : <Copy className="w-4 h-4" />} size="sm"
                      label={copied === entry.id ? 'Copied' : `Copy answer ${index + 1}`} onClick={() => void copy(entry.id, entry.result!)}
                    />
                  </div>
                  <MarkdownRenderer content={entry.result} />
                </div>
              )}
            </Card>
          </li>
        ))}
      </ol>

      {run.error && <Alert variant="error">{handleApiError(run.error)}</Alert>}

      <div className="flex flex-wrap items-center gap-3">
        <Button onClick={() => run.mutate()} disabled={run.isPending || !modelId || ready.length === 0}>
          <Play className="w-4 h-4" /> {ready.length === 0 ? 'Run' : `Run ${ready.length} ${ready.length === 1 ? 'prompt' : 'prompts'}`}
        </Button>
        <Button variant="secondary" disabled={run.isPending || entries.length >= MOST_PROMPTS} onClick={() => setEntries((all) => [...all, newEntry()])}>
          <Plus className="w-4 h-4" /> Add a prompt
        </Button>
        {run.isPending && (
          <span role="status" className="flex items-center gap-2 text-sm text-surface-600 dark:text-surface-300">
            <Spinner size="sm" /> The answers appear when all are finished.
          </span>
        )}
      </div>

      <BackgroundBatches />
    </div>
  );
}
