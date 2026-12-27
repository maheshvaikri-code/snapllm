// ============================================================================
// SnapLLM - Vision
// Ask questions about a picture
// ============================================================================

import { useCallback, useState } from 'react';
import { useMutation } from '@tanstack/react-query';
import { useDropzone } from 'react-dropzone';
import { Check, Copy, Eye, ImagePlus, Trash2, X } from 'lucide-react';
import { clsx } from 'clsx';
import NeedsModel from '../components/NeedsModel';
import { useModels } from '../hooks/useApi';
import { useSaved } from '../hooks/useSaved';
import { generateVision, handleApiError } from '../lib/api';
import { milliseconds } from '../lib/format';
import { resolveLoadedModelId } from '../lib/modelRouting';
import { Alert, Button, Card, EmptyState, IconButton, Select, Slider, Spinner, Textarea } from '../components/ui';
import { MarkdownRenderer } from '../components/ui/MarkdownRenderer';

interface Answer {
  id: string;
  imageUrl: string;
  imageName?: string;
  prompt: string;
  response: string;
  timestamp: string;
  modelId: string;
  modelName?: string;
  latencyMs?: number;
}

const QUESTIONS = [
  { label: 'Describe it', prompt: 'Describe this image in detail.' },
  { label: 'Read the text', prompt: 'Write down all text in this image exactly as it appears.' },
  { label: 'List the objects', prompt: 'List the objects in this image.' },
  { label: 'Explain the chart', prompt: 'Explain what this chart or diagram shows.' },
];

export default function Vision() {
  const { data } = useModels();
  const models = (data?.models ?? []).filter((model) => model.type === 'vision' && model.status === 'loaded');
  const [chosenModel, setChosenModel] = useState('');
  const modelId = resolveLoadedModelId(chosenModel, models);

  const [image, setImage] = useState<{ url: string; name: string } | null>(null);
  const [fileProblem, setFileProblem] = useState<string | null>(null);
  const [question, setQuestion] = useState('');
  const [temperature, setTemperature] = useState(0.7);
  const [length, setLength] = useState(1024);
  const [answers, setAnswers] = useSaved<Answer>('snapllm_vision_history');
  const [copied, setCopied] = useState<string | null>(null);

  const onDrop = useCallback((files: File[]) => {
    if (!files[0]) {
      setFileProblem('This file cannot be used. Choose a PNG, JPG or WebP image.');
      return;
    }
    const reader = new FileReader();
    reader.onload = () => {
      setFileProblem(null);
      setImage({ url: reader.result as string, name: files[0].name });
    };
    reader.onerror = () => setFileProblem('The file could not be read.');
    reader.readAsDataURL(files[0]);
  }, []);
  const { getRootProps, getInputProps, isDragActive, open } = useDropzone({
    noClick: true, noKeyboard: true,
    onDrop, maxFiles: 1, accept: { 'image/png': ['.png'], 'image/jpeg': ['.jpg', '.jpeg'], 'image/webp': ['.webp'] },
  });

  const ask = useMutation({
    mutationFn: async (prompt: string): Promise<Answer> => {
      const { url, name } = image!;
      const started = Date.now();
      const reply = await generateVision({
        model: modelId, images: [url.split(',')[1]], prompt, max_tokens: length, temperature,
      });
      return {
        id: crypto.randomUUID(), imageUrl: url, imageName: name, prompt, response: reply.response,
        timestamp: new Date().toISOString(), modelId, modelName: models.find((model) => model.id === modelId)?.name,
        latencyMs: Date.now() - started,
      };
    },
    onSuccess: (answer) => {
      setAnswers((all) => [answer, ...all]);
      setQuestion('');
    },
  });
  const ready = image !== null && modelId !== '' && !ask.isPending;

  const copy = async (answer: Answer) => {
    await navigator.clipboard.writeText(answer.response);
    setCopied(answer.id);
    setTimeout(() => setCopied(null), 2000);
  };

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Vision</h1>
        <p className="text-surface-500">Ask questions about a picture: what it shows, what is written on it, what a chart means.</p>
      </div>

      {data && models.length === 0 && (
        <NeedsModel title="Load a vision model first">
          Chat models cannot see pictures. A vision model has two files: the model and its projector (mmproj).
        </NeedsModel>
      )}

      <div className="grid lg:grid-cols-2 gap-6 items-start">
        <Card className="p-6 space-y-3">
          <h2 className="font-semibold text-surface-900 dark:text-white">1. Choose a picture</h2>
          {image ? (
            <div className="space-y-3">
              <img src={image.url} alt={image.name} className="max-h-80 mx-auto rounded-lg" />
              <div className="flex items-center gap-3">
                <span className="flex-1 min-w-0 truncate text-sm text-surface-600 dark:text-surface-300">{image.name}</span>
                <Button variant="secondary" size="sm" onClick={() => setImage(null)}><X className="w-4 h-4" /> Choose another</Button>
              </div>
            </div>
          ) : (
            <div
              {...getRootProps()}
              className={clsx(
                'p-10 text-center rounded-xl border-2 border-dashed transition-colors',
                isDragActive
                  ? 'border-brand-500 bg-brand-50 dark:bg-brand-900/20'
                  : 'border-surface-300 dark:border-surface-700',
              )}
            >
              <input {...getInputProps({ 'aria-label': 'Picture file' })} />
              <ImagePlus className="w-10 h-10 mx-auto text-surface-500" aria-hidden />
              <p className="mt-3 mb-3 text-surface-700 dark:text-surface-300">Drop a picture here (PNG, JPG or WebP), or</p>
              <Button variant="secondary" onClick={open}>Choose a picture</Button>
            </div>
          )}
          {fileProblem && <p role="alert" className="text-sm text-error-700 dark:text-error-300">{fileProblem}</p>}
        </Card>

        <Card className="p-6">
          <form className="space-y-4" onSubmit={(event) => { event.preventDefault(); ask.mutate(question.trim()); }}>
            <h2 className="font-semibold text-surface-900 dark:text-white">2. Ask about it</h2>
            <div className="flex flex-wrap gap-2">
              {QUESTIONS.map((entry) => (
                <Button key={entry.label} type="button" variant="secondary" size="sm" disabled={!ready} onClick={() => ask.mutate(entry.prompt)}>
                  {entry.label}
                </Button>
              ))}
            </div>
            <Textarea label="Or your own question" rows={3} value={question} onChange={(event) => setQuestion(event.target.value)} />
            {models.length > 1 && (
              <Select
                label="Model" value={modelId} onChange={(event) => setChosenModel(event.target.value)}
                options={[{ value: '', label: 'Choose a model' }, ...models.map((model) => ({ value: model.id, label: model.name }))]}
              />
            )}
            <details>
              <summary className="cursor-pointer text-sm font-medium text-surface-700 dark:text-surface-300">More settings</summary>
              <div className="space-y-4 mt-4">
                <Slider label="Creativity (low keeps to the facts)" min={0} max={2} step={0.1} value={temperature} onChange={setTemperature} />
                <Slider label="Longest answer, in tokens" min={64} max={4096} step={64} value={length} onChange={setLength} />
              </div>
            </details>
            {ask.error && <Alert variant="error">{handleApiError(ask.error)}</Alert>}
            <div className="flex items-center gap-3">
              <Button type="submit" disabled={!ready || !question.trim()}><Eye className="w-4 h-4" /> Ask</Button>
              {ask.isPending && (
                <span role="status" className="flex items-center gap-2 text-sm text-surface-600 dark:text-surface-300">
                  <Spinner size="sm" /> Looking at the picture
                </span>
              )}
              {!image && !ask.isPending && <span className="text-sm text-surface-500">Choose a picture first.</span>}
            </div>
          </form>
        </Card>
      </div>

      <section className="space-y-3" aria-labelledby="answers">
        <div className="flex flex-wrap items-center justify-between gap-3">
          <div>
            <h2 id="answers" className="text-lg font-semibold text-surface-900 dark:text-white">Answers</h2>
            <p className="text-sm text-surface-500">Every question is answered on its own; the model does not see earlier ones. The list stays in this browser.</p>
          </div>
          {answers.length > 0 && <Button variant="secondary" size="sm" onClick={() => setAnswers([])}><Trash2 className="w-4 h-4" /> Delete all</Button>}
        </div>
        {answers.length === 0 && <Card><EmptyState title="No answers yet" description="Choose a picture and ask something about it." /></Card>}
        {answers.map((answer) => (
          <Card key={answer.id} className="p-4 flex flex-col sm:flex-row gap-4">
            <img src={answer.imageUrl} alt={answer.imageName ?? 'The picture asked about'} className="w-28 h-28 object-cover rounded-lg shrink-0" />
            <div className="flex-1 min-w-0">
              <h3 className="font-medium text-surface-900 dark:text-white break-words">{answer.prompt}</h3>
              <div className="mt-1 text-surface-700 dark:text-surface-300"><MarkdownRenderer content={answer.response} /></div>
              <p className="mt-2 text-xs text-surface-500">
                {answer.modelName ?? answer.modelId}{answer.latencyMs ? ` · ${milliseconds(answer.latencyMs)}` : ''} · {new Date(answer.timestamp).toLocaleString()}
              </p>
            </div>
            <div className="flex sm:flex-col gap-1">
              <IconButton
                icon={copied === answer.id ? <Check className="w-4 h-4" /> : <Copy className="w-4 h-4" />}
                label={copied === answer.id ? 'Copied' : 'Copy the answer'} onClick={() => void copy(answer)}
              />
              <IconButton
                icon={<Trash2 className="w-4 h-4" />} label="Delete this answer"
                onClick={() => setAnswers((all) => all.filter((entry) => entry.id !== answer.id))}
              />
            </div>
          </Card>
        ))}
      </section>
    </div>
  );
}
