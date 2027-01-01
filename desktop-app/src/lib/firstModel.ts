// Helps new users to their first chat: which files can be loaded, and what to download

import { detectModelType, isProjectorFile, type ModelFit, type ModelSuggestions, type ScannedModel } from './api';

export interface SuggestedModel {
  name: string;
  text: string;
  repository: string;
  file: string;
  size: number;
  url: string;
}

/** A token is about three quarters of an English word */
const words = (tokens: number): number => {
  const all = tokens * 0.75;
  return all < 10 ? Math.max(1, Math.round(all)) : Math.round(all / 5) * 5;
};

const SPEEDS = { fast: 'Fast', good: 'Good speed', slow: 'Slow' };

/** What to expect from a model on the computer of the server */
export const fitText = ({ speed, tokens_per_second }: ModelFit): string =>
  (speed && tokens_per_second ? `${SPEEDS[speed]}: about ${words(tokens_per_second)} ${words(tokens_per_second) === 1 ? 'word' : 'words'} per second` : '');

/** What to know before choosing it, or an empty text */
export const fitWarning = ({ runs_on, tight }: ModelFit): string => {
  if (runs_on === 'too_large') return 'Too large for this computer';
  if (tight) return 'Needs most of the memory. Close other programs first';
  return runs_on === 'partly_gpu' ? 'Only a part of it fits on the graphics card' : '';
};

/** What the suggestions are based on */
export const computerText = ({ memory_bytes, gpu }: ModelSuggestions['computer']): string => {
  const gigabytes = (bytes: number) => `${Math.round(bytes / 1024 ** 3)} GB`;
  const card = gpu && (gpu.shares_memory || !gpu.memory_bytes ? gpu.name : `${gpu.name} (${gigabytes(gpu.memory_bytes)})`);
  return [card, memory_bytes && `${gigabytes(memory_bytes)} of memory`].filter(Boolean).join(gpu?.shares_memory ? ' with ' : ' and ');
};

/** Weights need their file size in memory, and chats need some more. */
export const isTooLarge = (size: number, memory = 0): boolean => memory > 0 && size * 1.2 > memory;

/** A model in several files is loaded through its first one. */
export const isFirstPart = (filename: string): boolean => {
  const part = filename.match(/-(\d{5})-of-\d{5}\.gguf$/i);
  return !part || part[1] === '00001';
};

/** Files that can be loaded for chats */
export const chatModels = (models: ScannedModel[]): ScannedModel[] => models.filter(({ filename, size_bytes }) =>
  size_bytes > 0 && detectModelType(filename) === 'llm' && !isProjectorFile(filename) && isFirstPart(filename));

export const modelIdFromPath = (path: string): string =>
  (path.split(/[/\\]/).pop() ?? '').replace(/\.(gguf|safetensors)$/i, '').toLowerCase().replace(/[^a-z0-9]/g, '-');

/** How long a download still takes, or an empty text while nobody can know */
export const timeLeft = (bytes: number, perSecond: number): string => {
  if (perSecond <= 0 || bytes <= 0) return '';
  const minutes = bytes / perSecond / 60;
  if (minutes < 1) return 'less than a minute left';
  if (minutes < 90) return `about ${Math.round(minutes)} ${Math.round(minutes) === 1 ? 'minute' : 'minutes'} left`;
  return `about ${Math.round(minutes / 60)} hours left`;
};

/** Decimal, like the sizes on download pages */
export const formatSize = (bytes: number): string =>
  bytes < 1e9 ? `${Math.max(1, Math.round(bytes / 1e6))} MB` : `${(bytes / 1e9).toFixed(1)} GB`;
