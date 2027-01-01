// Speech to text and text to speech

import { detectModelType, isProjectorFile, type ModelInfo, type ScannedModel } from './api';

const HF = 'https://huggingface.co/ggml-org';
const files = (repository: string, sizes: Record<string, number>) => Object.entries(sizes).map(([file, size]) => ({
  repository: `ggml-org/${repository}`, file, size, url: `${HF}/${repository}/resolve/main/${file}?download=true`,
}));

export interface SuggestedSpeechModel {
  name: string;
  text: string;
  files: Array<{ repository: string; file: string; size: number; url: string }>;
}

/** Each needs both files. All have the Apache 2.0 license. */
export const SUGGESTED_LISTENERS: SuggestedSpeechModel[] = [{
  name: 'Qwen3 ASR 0.6B', text: 'Writes down speech in 30 languages.',
  files: files('Qwen3-ASR-0.6B-GGUF', { 'Qwen3-ASR-0.6B-Q8_0.gguf': 804749536, 'mmproj-Qwen3-ASR-0.6B-Q8_0.gguf': 214392544 }),
}];
export const SUGGESTED_SPEAKERS: SuggestedSpeechModel[] = [
  {
    name: 'Soprano 1.1', text: 'Small and very fast. Speaks only English.',
    files: files('Soprano-1.1-80M-GGUF', { 'Soprano-1.1-80M-F32.gguf': 319015808, 'mmproj-Soprano-1.1-80M-F16.gguf': 60821216 }),
  },
  {
    name: 'Qwen3 TTS 1.7B', text: 'Speaks ten languages. Needs more memory and time.',
    files: files('Qwen3-TTS-12Hz-1.7B-Base-GGUF', {
      'Qwen3-TTS-12Hz-1.7B-Base-Q4_K_M.gguf': 1035965280, 'mmproj-Qwen3-TTS-12Hz-1.7B-Base-Q8_0.gguf': 446422912,
    }),
  },
];

const LISTENS = /asr|whisper|transcri|parakeet|canary/i;
const SPEAKS = /tts|soprano|kokoro|speech/i;

/** The type is only known for models on this computer, so for others the name has to tell it. */
export const isListener = ({ id, type }: Pick<ModelInfo, 'id' | 'type'>): boolean =>
  type === 'transcription' || (id.includes('/') && LISTENS.test(id));
export const isSpeaker = ({ id, type }: Pick<ModelInfo, 'id' | 'type'>): boolean =>
  type === 'speech' || (id.includes('/') && SPEAKS.test(id) && !LISTENS.test(id));

/** Without the ending, "mmproj" and the kind of numbers, which can differ between the two files */
const family = (filename: string): string =>
  filename.toLowerCase().replace(/\.gguf$/, '').replace(/^mmproj[-_.]|[-_.]mmproj/, '').replace(/[-_.](b?f16|f32|i?q\d\w*)$/, '');

/** The second file of a model, if there is one with a matching name */
export const projectorFor = (path: string, all: ScannedModel[]): ScannedModel | undefined => {
  const filename = path.split(/[/\\]/).pop() ?? '';
  const folder = path.slice(0, path.length - filename.length);
  const matching = all.filter((file) => isProjectorFile(file.filename) && family(file.path.split(/[/\\]/).pop() ?? '') === family(filename));
  return matching.find((file) => file.path.startsWith(folder)) ?? matching[0];
};

/** Files in the models folder that can be loaded, each with its second file */
export const speechFiles = (all: ScannedModel[], listens: boolean): Array<{ model: ScannedModel; projector?: ScannedModel }> =>
  all.filter(({ filename, size_bytes }) => size_bytes > 0 && !isProjectorFile(filename) && detectModelType(filename) === 'speech'
    && LISTENS.test(filename) === listens)
    .map((model) => ({ model, projector: projectorFor(model.path, all) }));

export interface SpokenPart { start: number; end: number; text: string }

const clock = (seconds: number): string => {
  const all = Math.round(seconds * 1000);
  const pad = (value: number, digits = 2) => String(value).padStart(digits, '0');
  return `${pad(Math.floor(all / 3600000))}:${pad(Math.floor(all / 60000) % 60)}:${pad(Math.floor(all / 1000) % 60)},${pad(all % 1000, 3)}`;
};

/** The format that video players and YouTube read */
export const subtitles = (parts: SpokenPart[]): string =>
  parts.map(({ start, end, text }, index) => `${index + 1}\n${clock(start)} --> ${clock(end)}\n${text.replace(/\s+/g, ' ').trim()}\n`).join('\n');

/** 1:05 */
export const minutes = (seconds: number): string => `${Math.floor(seconds / 60)}:${String(Math.floor(seconds % 60)).padStart(2, '0')}`;

/** Samples from -1 to 1 as a WAV file with one channel */
export const wavFile = (samples: Float32Array, rate: number): Blob => {
  const data = new DataView(new ArrayBuffer(44 + samples.length * 2));
  const text = (at: number, value: string) => [...value].forEach((letter, index) => data.setUint8(at + index, letter.charCodeAt(0)));
  text(0, 'RIFF'); data.setUint32(4, 36 + samples.length * 2, true); text(8, 'WAVEfmt ');
  data.setUint32(16, 16, true); data.setUint16(20, 1, true); data.setUint16(22, 1, true);
  data.setUint32(24, rate, true); data.setUint32(28, rate * 2, true); data.setUint16(32, 2, true); data.setUint16(34, 16, true);
  text(36, 'data'); data.setUint32(40, samples.length * 2, true);
  samples.forEach((sample, index) => data.setInt16(44 + index * 2, Math.round(Math.max(-1, Math.min(1, sample)) * 32767), true));
  return new Blob([data], { type: 'audio/wav' });
};

export class UnusableRecording extends Error {}

/** The server refuses larger requests */
export const LARGEST_RECORDING = 30e6;
const RATE = 16000;
const SECONDS_AS_WAV = Math.floor(LARGEST_RECORDING / (RATE * 2));
export const MOST_MINUTES = Math.floor(SECONDS_AS_WAV / 60);

/** Models read WAV, MP3 and FLAC. The browser turns everything else into WAV. */
export async function usableRecording(file: Blob, name: string): Promise<{ file: Blob; name: string }> {
  if (/\.(wav|mp3|flac)$/i.test(name) && file.size <= LARGEST_RECORDING) return { file, name };
  if (file.size > 500e6) throw new UnusableRecording('This file is too large. Cut it into parts first.');
  let sound: AudioBuffer;
  const context = new AudioContext();
  try {
    sound = await context.decodeAudioData(await file.arrayBuffer());
  } catch {
    throw new UnusableRecording('This browser cannot read the sound of this file. Try an MP3 or WAV file.');
  } finally {
    void context.close();
  }
  if (sound.duration > SECONDS_AS_WAV) {
    throw new UnusableRecording(`This recording is too long. Files other than small MP3 or FLAC files can have up to ${MOST_MINUTES} minutes. Save it as MP3 or cut it into parts.`);
  }
  const converter = new OfflineAudioContext(1, Math.max(1, Math.ceil(sound.duration * RATE)), RATE);
  const source = converter.createBufferSource();
  source.buffer = sound;
  source.connect(converter.destination);
  source.start();
  return { file: wavFile((await converter.startRendering()).getChannelData(0), RATE), name: 'recording.wav' };
}
