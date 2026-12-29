// Large files whose requests are answered in the background, also after this page is closed

import { useRef, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Download, FileText, Play, Trash2, X } from 'lucide-react';
import { useModels } from '../hooks/useApi';
import { cancelBatch, deleteBatch, getFileText, handleApiError, listBatches, startBatch, type BatchJob } from '../lib/api';
import { MOST_FILE_BYTES, MOST_REQUESTS, readRequestFile, toCsv, toRequests, type RequestFile } from '../lib/batch';
import { loadedChatModels, resolveLoadedModelId } from '../lib/modelRouting';
import { useMe } from '../lib/roles';
import { Alert, Badge, Button, Card, Input, Modal, Progress, Select, Spinner, Textarea, Toggle, type BadgeVariant } from './ui';

const STATES: Record<BatchJob['status'], { label: string; variant: BadgeVariant }> = {
  in_progress: { label: 'Running', variant: 'info' },
  finalizing: { label: 'Almost done', variant: 'info' },
  completed: { label: 'Done', variant: 'success' },
  cancelling: { label: 'Stopping', variant: 'warning' },
  cancelled: { label: 'Stopped', variant: 'default' },
  expired: { label: 'Out of time', variant: 'warning' },
  failed: { label: 'Not started', variant: 'error' },
};

const count = (value: number) => value.toLocaleString('en-US');
const isActive = ({ status }: BatchJob) => status === 'in_progress' || status === 'finalizing' || status === 'cancelling';

function save(text: string, name: string, type: string) {
  const url = URL.createObjectURL(new Blob([text], { type }));
  const link = document.createElement('a');
  link.href = url;
  link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

export default function BackgroundBatches() {
  const queryClient = useQueryClient();
  const isAdmin = useMe()?.role === 'admin';
  const [everybody, setEverybody] = useState(false);
  const jobs = useQuery({
    queryKey: ['batches', everybody], queryFn: () => listBatches(everybody),
    refetchInterval: ({ state }) => (state.data?.some(isActive) ? 2000 : 15000),
  });
  const reload = () => queryClient.invalidateQueries({ queryKey: ['batches'] });

  return (
    <section id="large-files" aria-labelledby="large-files-title" className="space-y-4 pt-6 border-t border-surface-200 dark:border-surface-700">
      <div>
        <h2 id="large-files-title" className="text-xl font-semibold text-surface-900 dark:text-white">Large files in the background</h2>
        <p className="text-surface-500 max-w-3xl">
          Get answers to up to {count(MOST_REQUESTS)} questions. SnapLLM works on them when nobody is chatting, and you can close this page.
        </p>
      </div>
      <NewJob onStarted={reload} />
      {isAdmin && <Toggle checked={everybody} onChange={setEverybody} label="Show the files of everybody" />}
      {jobs.error && <Alert variant="error">{handleApiError(jobs.error)}</Alert>}
      {jobs.isLoading && <Spinner size="sm" />}
      {jobs.data && jobs.data.length > 0 && (
        <ul className="space-y-3" aria-label="Files in the background">
          {jobs.data.map((job) => <li key={job.id}><Job job={job} onChanged={reload} /></li>)}
        </ul>
      )}
    </section>
  );
}

function NewJob({ onStarted }: { onStarted: () => void }) {
  const { data } = useModels();
  const models = loadedChatModels(data?.models);
  const [file, setFile] = useState<{ name: string; text: string; info: RequestFile } | null>(null);
  const [problem, setProblem] = useState<string | null>(null);
  const [chosenModel, setChosenModel] = useState('');
  const [instruction, setInstruction] = useState('');
  const [maxTokens, setMaxTokens] = useState('512');
  const [window, setWindow] = useState('24h');
  const input = useRef<HTMLInputElement>(null);
  const model = resolveLoadedModelId(chosenModel, models);
  const tokens = Number(maxTokens);
  const tokensFit = Number.isInteger(tokens) && tokens >= 1 && tokens <= 32768;

  const start = useMutation({
    mutationFn: async ({ name, text, info }: NonNullable<typeof file>) => {
      const requests = new Blob([info.plain ? toRequests(text, model, instruction, tokens) : text]);
      if (requests.size > MOST_FILE_BYTES) throw new Error('With the instruction, which goes with each question, this is too much. Shorten it, or split the file.');
      return startBatch(requests, name, info.endpoint, window);
    },
    onSuccess: () => { setFile(null); onStarted(); },
  });

  const open = async (chosen: File | undefined) => {
    if (!chosen) return;
    start.reset();
    setFile(null);
    setProblem(null);
    try {
      if (chosen.size > MOST_FILE_BYTES) throw new Error('The file is too large. At most 30 MB fit into one, so split it into several.');
      const text = await chosen.text();
      setFile({ name: chosen.name, text, info: readRequestFile(text) });
    } catch (reason) {
      setProblem((reason as Error).message);
    }
  };

  return (
    <Card className="p-5 space-y-4">
      <div className="flex flex-wrap items-center gap-3">
        <input ref={input} type="file" accept=".txt,.jsonl,text/plain" className="hidden" aria-label="File with questions"
          onChange={(event) => { void open(event.target.files?.[0]); event.target.value = ''; }} />
        <Button variant="secondary" onClick={() => input.current?.click()} disabled={start.isPending}>
          <FileText className="w-4 h-4" /> {file ? 'Choose another file' : 'Choose a file'}
        </Button>
        <p className="text-sm text-surface-600 dark:text-surface-300 break-all">
          {file ? <><strong className="font-medium">{file.name}</strong> · {count(file.info.count)} {file.info.count === 1 ? 'question' : 'questions'}</>
            : 'A text file with one question on each line, or a .jsonl file as for the OpenAI API.'}
        </p>
      </div>
      {problem && <Alert variant="error">{problem}</Alert>}
      {file && (
        <>
          {file.info.plain && (
            <>
              {data && models.length === 0 && <Alert variant="warning">Load a model first, so that you can choose it here.</Alert>}
              <Textarea label="Instruction for all questions (optional)" rows={2} value={instruction}
                onChange={(event) => setInstruction(event.target.value)} placeholder="Answer in one sentence." />
              <div className="grid sm:grid-cols-2 gap-4">
                <Select label="Model for the file" value={model} onChange={(event) => setChosenModel(event.target.value)}
                  options={[{ value: '', label: 'Choose a model' }, ...models.map(({ id, name }) => ({ value: id, label: name }))]} />
                <Input label="Longest answer (tokens)" type="number" min={1} max={32768} value={maxTokens}
                  onChange={(event) => setMaxTokens(event.target.value)} error={tokensFit ? undefined : 'Enter a number from 1 to 32768.'} />
              </div>
            </>
          )}
          <div className="flex flex-wrap items-end gap-4">
            <Select label="Give up after" value={window} onChange={(event) => setWindow(event.target.value)}
              options={[{ value: '24h', label: '1 day' }, { value: '7d', label: '7 days' }]} />
            <Button onClick={() => start.mutate(file)} isLoading={start.isPending} disabled={start.isPending || (file.info.plain && (!model || !tokensFit))}>
              <Play className="w-4 h-4" /> Start in the background
            </Button>
          </div>
        </>
      )}
      {start.error && <Alert variant="error">{handleApiError(start.error)}</Alert>}
    </Card>
  );
}

function Job({ job, onChanged }: { job: BatchJob; onChanged: () => void }) {
  const { total, completed, failed } = job.request_counts;
  const mine = job.owner?.is_me ?? true;
  const name = job.metadata?.name || job.id;
  const state = STATES[job.status];
  const cancel = useMutation({ mutationFn: () => cancelBatch(job.id), onSettled: onChanged });
  const download = useMutation({
    mutationFn: async (table: boolean) => {
      const [answers, errors] = await Promise.all([job.output_file_id, job.error_file_id].map((id) => (id ? getFileText(id) : '')));
      const start = name.replace(/\.[^.]*$/, '');
      if (!table) return save([answers, errors].filter(Boolean).join(''), `${start}-answers.jsonl`, 'application/jsonl');
      // The questions are nice to have. Somebody may have deleted their file
      const requests = await getFileText(job.input_file_id).catch(() => '');
      save(toCsv(requests, answers, errors), `${start}-answers.csv`, 'text/csv');
    },
  });
  const [deleting, setDeleting] = useState(false);
  const remove = useMutation({ mutationFn: () => deleteBatch(job.id), onSuccess: () => { setDeleting(false); onChanged(); } });
  const wrong = job.errors?.data ?? [];

  return (
    <Card className="p-4 space-y-3" data-testid={`batch-${job.id}`}>
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div className="min-w-0">
          <div className="flex flex-wrap items-center gap-2">
            <h3 className="font-medium text-surface-900 dark:text-white break-all">{name}</h3>
            <Badge variant={state.variant}>{state.label}</Badge>
          </div>
          <p className="text-sm text-surface-500">
            {new Date(job.created_at * 1000).toLocaleString()}{job.owner && !mine && ` · ${job.owner.name}`}
            {total > 0 && ` · ${count(completed)} of ${count(total)} answered`}{failed > 0 && `, ${count(failed)} without an answer`}
          </p>
        </div>
        <div className="flex flex-wrap gap-2">
          {mine && !isActive(job) && (job.output_file_id || job.error_file_id) && (
            <>
              <Button size="sm" onClick={() => download.mutate(true)} disabled={download.isPending} aria-label={`Download a table of ${name}`}>
                <Download className="w-4 h-4" /> Table (CSV)
              </Button>
              <Button size="sm" variant="secondary" onClick={() => download.mutate(false)} disabled={download.isPending} aria-label={`Download all details of ${name}`}>
                <Download className="w-4 h-4" /> All details (JSONL)
              </Button>
            </>
          )}
          {job.status === 'in_progress' && (
            <Button size="sm" variant="secondary" onClick={() => cancel.mutate()} disabled={cancel.isPending} aria-label={`Stop ${name}`}>
              <X className="w-4 h-4" /> Stop
            </Button>
          )}
          {mine && !isActive(job) && (
            <Button size="sm" variant="secondary" onClick={() => { remove.reset(); setDeleting(true); }} aria-label={`Delete ${name}`}>
              <Trash2 className="w-4 h-4" /> Delete
            </Button>
          )}
        </div>
      </div>
      {isActive(job) && <Progress value={completed + failed} max={Math.max(total, 1)} size="sm" />}
      {job.waiting_for && <Alert variant="warning">Waiting: {job.waiting_for}</Alert>}
      {wrong.length > 0 && (
        <Alert variant="error" title="Correct these lines and choose the file again">
          <ul>{wrong.slice(0, 5).map(({ line, message }) => <li key={`${line}${message}`}>{line ? `Line ${line}: ` : ''}{message}</li>)}</ul>
          {wrong.length > 5 && <p>There are more.</p>}
        </Alert>
      )}
      {(cancel.error || download.error) && <Alert variant="error">{handleApiError(cancel.error ?? download.error)}</Alert>}
      <Modal
        isOpen={deleting} onClose={() => setDeleting(false)} title={`Delete ${name}?`}
        footer={(
          <>
            <Button variant="secondary" onClick={() => setDeleting(false)}>Cancel</Button>
            <Button variant="danger" onClick={() => remove.mutate()} isLoading={remove.isPending}>Delete</Button>
          </>
        )}
      >
        <p className="text-surface-600 dark:text-surface-300">The questions and answers are deleted from the server. What you have downloaded stays.</p>
        {remove.error && <Alert variant="error" className="mt-4">{handleApiError(remove.error)}</Alert>}
      </Modal>
    </Card>
  );
}
