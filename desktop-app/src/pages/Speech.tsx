// ============================================================================
// SnapLLM - Speech
// Write down what somebody says, and read texts aloud
// ============================================================================

import { useCallback, useEffect, useRef, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { useDropzone } from 'react-dropzone';
import { Check, Copy, Download, FileAudio, FolderOpen, Mic, Square, Volume2, X } from 'lucide-react';
import { clsx } from 'clsx';
import { useModels } from '../hooks/useApi';
import { getConfig, getFolderScan, handleApiError, loadModel, speakText, transcribe, type Transcription } from '../lib/api';
import { formatSize, modelIdFromPath } from '../lib/firstModel';
import { resolveLoadedModelId } from '../lib/modelRouting';
import { canOpen, useMe } from '../lib/roles';
import {
  MOST_MINUTES, SUGGESTED_LISTENERS, SUGGESTED_SPEAKERS, UnusableRecording, isListener, isSpeaker, minutes, speechFiles, subtitles, usableRecording,
} from '../lib/speech';
import { Alert, Button, Card, Select, Spinner, Textarea, Toggle } from '../components/ui';

const LANGUAGES = [
  ['zh', 'Chinese'], ['en', 'English'], ['fr', 'French'], ['de', 'German'], ['it', 'Italian'], ['ja', 'Japanese'], ['ko', 'Korean'],
  ['pt', 'Portuguese'], ['ru', 'Russian'], ['es', 'Spanish'],
].map(([value, label]) => ({ value, label }));

const problemOf = (error: unknown): string => (error instanceof UnusableRecording ? error.message : handleApiError(error));

const save = (content: Blob, name: string) => {
  const url = URL.createObjectURL(content);
  const link = document.createElement('a');
  link.href = url;
  link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
};

/** Shown until there is a model: what to download, and a button once it is in the models folder */
function GetModel({ listens }: { listens: boolean }) {
  const queryClient = useQueryClient();
  const mayLoad = canOpen(useMe()?.role, '/models');
  const { data: folder } = useQuery({
    queryKey: ['config'], queryFn: getConfig, enabled: mayLoad, select: (config) => config.default_models_path,
  });
  const { data: scan } = useQuery({
    queryKey: ['folderScan', folder], queryFn: () => getFolderScan(folder!), enabled: mayLoad && !!folder, refetchInterval: 10000, retry: false,
  });
  const load = useMutation({
    mutationFn: ({ path, projector }: { path: string; projector: string }) =>
      loadModel({ model_id: modelIdFromPath(path), file_path: path, mmproj_path: projector, strategy: 'auto', model_type: 'auto' }),
    onSuccess: () => queryClient.invalidateQueries({ queryKey: ['models'] }),
  });
  const found = scan ? speechFiles(scan.models, listens) : [];
  const suggested = listens ? SUGGESTED_LISTENERS : SUGGESTED_SPEAKERS;

  return (
    <div className="space-y-4">
      <p className="text-surface-600 dark:text-surface-300">
        This needs a model that {listens ? 'understands speech' : 'can speak'}. It works next to the model that you chat with.
        {!mayLoad && ` Ask an admin or operator of this server to load one, such as ${suggested[0].name}.`}
      </p>
      {load.error && <Alert variant="error">{handleApiError(load.error)}</Alert>}
      {mayLoad && found.map(({ model, projector }) => (
        <div key={model.path} className="flex flex-wrap items-center justify-between gap-3">
          <div className="min-w-0">
            <p className="break-all">{model.filename} <span className="text-sm text-surface-500">{formatSize(model.size_bytes)}</span></p>
            {!projector && <p className="text-sm text-surface-500">Its second file is missing. The name begins with mmproj, and it is offered next to the model.</p>}
          </div>
          <Button
            size="sm" isLoading={load.isPending && load.variables.path === model.path} disabled={load.isPending || !projector}
            onClick={() => load.mutate({ path: model.path, projector: projector!.path })} aria-label={`Load ${model.filename}`}
          >
            Load
          </Button>
        </div>
      ))}
      {mayLoad && scan && !found.some(({ projector }) => projector) && (
        <>
          <ul className="space-y-3">
            {suggested.map(({ name, text, files }) => (
              <li key={name} className="p-4 rounded-xl border border-surface-200 dark:border-surface-700 space-y-2">
                <p className="font-medium text-surface-900 dark:text-white">{name}</p>
                <p className="text-sm text-surface-500">{text} It has two files, and both are needed.</p>
                {files.map(({ file, size, url }, index) => (
                  <a key={url} href={url} target="_blank" rel="noopener noreferrer"
                    className="flex items-center gap-2 text-sm font-medium text-brand-600 dark:text-brand-400 underline">
                    <Download className="w-4 h-4" aria-hidden />
                    <span>Download file {index + 1} of 2 <span className="sr-only">of {name}, {file}, </span>({formatSize(size)})</span>
                  </a>
                ))}
              </li>
            ))}
          </ul>
          <p className="text-sm text-surface-500">From Hugging Face, with the free Apache 2.0 license. Move the files into this folder on the computer that runs SnapLLM. The model then appears here by itself.</p>
          <p className="flex items-start gap-2 text-sm"><FolderOpen className="w-4 h-4 mt-0.5 shrink-0 text-surface-500" aria-hidden /><code className="break-all">{folder}</code></p>
        </>
      )}
    </div>
  );
}

/** Records with the microphone. The browser asks for permission first. */
function useRecorder(onDone: (recording: Blob) => void, onProblem: (problem: string) => void) {
  const recorder = useRef<MediaRecorder | null>(null);
  const [seconds, setSeconds] = useState<number | null>(null);
  const asking = useRef(false);
  const recording = seconds !== null;

  useEffect(() => {
    if (!recording) return undefined;
    const started = Date.now();
    const timer = setInterval(() => {
      const passed = (Date.now() - started) / 1000;
      setSeconds(passed);
      if (passed >= MOST_MINUTES * 60 && recorder.current?.state === 'recording') recorder.current.stop();
    }, 250);
    return () => clearInterval(timer);
  }, [recording]);
  // The microphone must not stay on when the page is left
  const left = useRef(false);
  useEffect(() => {
    left.current = false;
    return () => {
      left.current = true;
      recorder.current?.stream.getTracks().forEach((track) => track.stop());
    };
  }, []);

  const start = async () => {
    if (asking.current || recorder.current) return;  // The browser still asks for permission
    if (!navigator.mediaDevices?.getUserMedia || typeof MediaRecorder === 'undefined') {
      onProblem('Browsers only allow the microphone on https pages or on the computer that runs SnapLLM. You can still choose a file.');
      return;
    }
    let stream: MediaStream;
    asking.current = true;
    try {
      stream = await navigator.mediaDevices.getUserMedia({ audio: true });
    } catch {
      onProblem('The microphone cannot be used. Allow it for this page in the browser, and check that one is connected.');
      return;
    } finally {
      asking.current = false;
    }
    if (left.current) return stream.getTracks().forEach((track) => track.stop());
    const parts: Blob[] = [];
    let next: MediaRecorder;
    try {
      next = new MediaRecorder(stream);
    } catch {
      stream.getTracks().forEach((track) => track.stop());
      onProblem('This browser cannot record. You can still choose a file.');
      return;
    }
    next.ondataavailable = ({ data }) => parts.push(data);
    next.onstop = () => {
      stream.getTracks().forEach((track) => track.stop());
      recorder.current = null;
      if (left.current) return;
      setSeconds(null);
      onDone(new Blob(parts, { type: next.mimeType }));
    };
    recorder.current = next;
    next.start();
    setSeconds(0);
  };
  return { seconds, start, stop: () => recorder.current?.stop() };
}

function Listening({ models }: { models: string[] }) {
  const [chosen, setChosen] = useState('');
  const model = resolveLoadedModelId(chosen, models.map((id) => ({ id }))) || models[0];
  const [recording, setRecording] = useState<{ file: Blob; name: string; url: string } | null>(null);
  const [problem, setProblem] = useState<string | null>(null);
  const [language, setLanguage] = useState('');
  const [names, setNames] = useState('');
  const [withTimes, setWithTimes] = useState(false);
  const [written, setWritten] = useState('');
  const [result, setResult] = useState<Transcription | null>(null);
  const [copied, setCopied] = useState(false);
  const cancel = useRef<AbortController | null>(null);
  useEffect(() => () => cancel.current?.abort(), []);
  const url = recording?.url;
  useEffect(() => () => { if (url) URL.revokeObjectURL(url); }, [url]);

  const use = useCallback((file: Blob, name: string) => {
    setProblem(null);
    setResult(null);
    setWritten('');
    setRecording({ file, name, url: URL.createObjectURL(file) });
  }, []);
  const recorder = useRecorder((file) => use(file, 'My recording'), setProblem);
  const { getRootProps, getInputProps, isDragActive, open } = useDropzone({
    noClick: true, noKeyboard: true, maxFiles: 1, accept: { 'audio/*': [], 'video/*': [] },
    onDrop: ([file]) => { if (file) use(file, file.name); else setProblem('This file cannot be used. Choose one file with sound.'); },
  });

  const write = useMutation({
    mutationFn: async () => {
      setResult(null);
      setWritten('');
      cancel.current = new AbortController();
      const usable = await usableRecording(recording!.file, recording!.name);
      return transcribe({
        model, ...usable, language, prompt: names.trim(), withTimes, signal: cancel.current.signal,
        onText: (text) => setWritten((all) => all + text),
      });
    },
    onSuccess: setResult,
  });
  const stopped = write.error instanceof DOMException && write.error.name === 'AbortError';
  const text = result?.text ?? written;

  return (
    <div className="space-y-4">
      {recorder.seconds !== null ? (
        <div className="p-8 text-center rounded-xl border-2 border-error-500 space-y-3">
          <p role="status" className="text-surface-800 dark:text-surface-200">
            <span className="inline-block w-3 h-3 mr-2 rounded-full bg-error-500" aria-hidden />Recording
          </p>
          <p className="text-2xl tabular-nums text-surface-900 dark:text-white">{minutes(recorder.seconds)}</p>
          <Button variant="danger" onClick={recorder.stop}><Square className="w-4 h-4" aria-hidden /> Stop recording</Button>
        </div>
      ) : recording ? (
        <div className="space-y-2">
          <div className="flex items-center gap-3">
            <FileAudio className="w-5 h-5 shrink-0 text-surface-500" aria-hidden />
            <span className="flex-1 min-w-0 truncate text-sm text-surface-700 dark:text-surface-300">{recording.name}</span>
            <Button variant="secondary" size="sm" disabled={write.isPending} onClick={() => setRecording(null)}><X className="w-4 h-4" aria-hidden /> Choose another</Button>
          </div>
          <audio controls src={recording.url} className="block w-full min-w-0 dark:[color-scheme:dark]" aria-label="Your recording" />
        </div>
      ) : (
        <div
          {...getRootProps()}
          className={clsx(
            'p-8 text-center rounded-xl border-2 border-dashed transition-colors',
            isDragActive ? 'border-brand-500 bg-brand-50 dark:bg-brand-900/20' : 'border-surface-300 dark:border-surface-700',
          )}
        >
          <input {...getInputProps({ 'aria-label': 'Sound file' })} />
          <p className="mb-3 text-surface-700 dark:text-surface-300">Drop a sound or video file here, or</p>
          <div className="flex flex-wrap justify-center gap-2">
            <Button onClick={() => { setProblem(null); void recorder.start(); }}><Mic className="w-4 h-4" aria-hidden /> Record</Button>
            <Button variant="secondary" onClick={open}>Choose a file</Button>
          </div>
        </div>
      )}
      {problem && <p role="alert" className="text-sm text-error-700 dark:text-error-300">{problem}</p>}

      <Select label="Spoken language" value={language} onChange={(event) => setLanguage(event.target.value)}
        options={[{ value: '', label: 'Find out by itself' }, ...LANGUAGES]} />
      {models.length > 1 && (
        <Select label="Model" value={model} onChange={(event) => setChosen(event.target.value)} options={models.map((id) => ({ value: id, label: id }))} />
      )}
      <details>
        <summary className="cursor-pointer text-sm font-medium text-surface-700 dark:text-surface-300">More settings</summary>
        <div className="space-y-4 mt-4">
          <Textarea label="Names and rare words that occur (helps to spell them)" rows={2} value={names} onChange={(event) => setNames(event.target.value)} />
          <Toggle label="With times, for subtitles" checked={withTimes} onChange={setWithTimes} />
        </div>
      </details>

      {write.error && !stopped && <Alert variant="error">{problemOf(write.error)}</Alert>}
      <div className="flex flex-wrap items-center gap-3">
        <Button disabled={!recording || write.isPending} onClick={() => write.mutate()}>Write it down</Button>
        {write.isPending && (
          <>
            <Button variant="secondary" onClick={() => cancel.current?.abort()}>Stop</Button>
            <span role="status" className="flex items-center gap-2 text-sm text-surface-600 dark:text-surface-300"><Spinner size="sm" /> Listening</span>
          </>
        )}
        {!recording && recorder.seconds === null && <span className="text-sm text-surface-500">Record something or choose a file first.</span>}
      </div>

      {(text || result) && (
        <section aria-label="What was said" className="space-y-3">
          <div className="p-4 max-h-96 overflow-y-auto rounded-xl bg-surface-50 dark:bg-surface-800 text-surface-900 dark:text-surface-100" tabIndex={0} role="group" aria-label="Text">
            {result?.segments?.length ? result.segments.map((part) => (
              <p key={part.start} className="flex gap-3 mb-1">
                <span className="shrink-0 tabular-nums text-sm leading-6 text-surface-500">{minutes(part.start)}</span><span>{part.text}</span>
              </p>
            )) : <p className="whitespace-pre-wrap">{text || 'No speech was found in this recording.'}</p>}
          </div>
          {result?.text && (
            <div className="flex flex-wrap items-center gap-2">
              <Button variant="secondary" size="sm" onClick={() => {
                void navigator.clipboard.writeText(result.text).then(() => { setCopied(true); setTimeout(() => setCopied(false), 2000); });
              }}>
                {copied ? <Check className="w-4 h-4" aria-hidden /> : <Copy className="w-4 h-4" aria-hidden />} {copied ? 'Copied' : 'Copy'}
              </Button>
              <Button variant="secondary" size="sm" onClick={() => save(new Blob([result.text], { type: 'text/plain' }), 'transcript.txt')}>
                <Download className="w-4 h-4" aria-hidden /> Text
              </Button>
              {!!result.segments?.length && (
                <Button variant="secondary" size="sm" onClick={() => save(new Blob([subtitles(result.segments!)], { type: 'text/plain' }), 'subtitles.srt')}>
                  <Download className="w-4 h-4" aria-hidden /> Subtitles
                </Button>
              )}
            </div>
          )}
        </section>
      )}
    </div>
  );
}

function Speaking({ models }: { models: string[] }) {
  const [chosen, setChosen] = useState('');
  const model = resolveLoadedModelId(chosen, models.map((id) => ({ id }))) || models[0];
  const [text, setText] = useState('');
  const [language, setLanguage] = useState('');
  const [sound, setSound] = useState<{ url: string; file: Blob } | null>(null);
  const url = sound?.url;
  useEffect(() => () => { if (url) URL.revokeObjectURL(url); }, [url]);
  const cancel = useRef<AbortController | null>(null);
  useEffect(() => () => cancel.current?.abort(), []);
  const speak = useMutation({
    mutationFn: () => {
      cancel.current = new AbortController();
      return speakText({ model, input: text.trim(), language, signal: cancel.current.signal });
    },
    onSuccess: (file) => setSound({ file, url: URL.createObjectURL(file) }),
  });
  const stopped = cancel.current?.signal.aborted;
  const letters = [...text].length;

  return (
    <form className="space-y-4" onSubmit={(event) => { event.preventDefault(); speak.mutate(); }}>
      <Textarea label="Text" rows={6} value={text} onChange={(event) => setText(event.target.value)} />
      <p className={clsx('text-sm', letters > 4096 ? 'text-error-700 dark:text-error-300' : 'text-surface-500')}>
        {letters.toLocaleString()} of 4,096 characters
      </p>
      <Select label="Language of the text" value={language} onChange={(event) => setLanguage(event.target.value)}
        options={[{ value: '', label: 'Automatic (English for Latin letters)' }, ...LANGUAGES]} />
      {models.length > 1 && (
        <Select label="Model" value={model} onChange={(event) => setChosen(event.target.value)} options={models.map((id) => ({ value: id, label: id }))} />
      )}
      {speak.error && !stopped && <Alert variant="error">{problemOf(speak.error)}</Alert>}
      <div className="flex flex-wrap items-center gap-3">
        <Button type="submit" disabled={!text.trim() || letters > 4096 || speak.isPending}><Volume2 className="w-4 h-4" aria-hidden /> Make the sound</Button>
        {speak.isPending && (
          <>
            <Button type="button" variant="secondary" onClick={() => cancel.current?.abort()}>Stop</Button>
            <span role="status" className="flex items-center gap-2 text-sm text-surface-600 dark:text-surface-300"><Spinner size="sm" /> Speaking</span>
          </>
        )}
      </div>
      {sound && (
        <div className="space-y-2">
          <audio controls autoPlay src={sound.url} className="block w-full min-w-0 dark:[color-scheme:dark]" aria-label="The spoken text" />
          <Button type="button" variant="secondary" size="sm" onClick={() => save(sound.file, sound.file.type.includes('mpeg') ? 'speech.mp3' : 'speech.wav')}>
            <Download className="w-4 h-4" aria-hidden /> Download
          </Button>
        </div>
      )}
      <p className="text-sm text-surface-500">The voice is made by a computer. Say so when you share it.</p>
    </form>
  );
}

export default function Speech() {
  const { data } = useModels();
  const loaded = (data?.models ?? []).filter(({ status }) => status === 'loaded');
  const listeners = loaded.filter(isListener).map(({ id }) => id);
  const speakers = loaded.filter(isSpeaker).map(({ id }) => id);

  return (
    <div className="space-y-6">
      <div>
        <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Speech</h1>
        <p className="text-surface-500">
          Write down what somebody says, or have a text read aloud. Nothing is kept: save what you need before you leave this page.
        </p>
      </div>
      <div className="grid lg:grid-cols-2 gap-6 items-start">
        <Card className="min-w-0 p-4 sm:p-6 space-y-4">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Speech to text</h2>
          {data && (listeners.length > 0 ? <Listening models={listeners} /> : <GetModel listens />)}
        </Card>
        <Card className="min-w-0 p-4 sm:p-6 space-y-4">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Text to speech</h2>
          {data && (speakers.length > 0 ? <Speaking models={speakers} /> : <GetModel listens={false} />)}
        </Card>
      </div>
    </div>
  );
}
