// Helps new users to their first chat: which files can be loaded, and what to download

import { detectModelType, isProjectorFile, type ScannedModel } from './api';

/** Unknown memory is treated as 8 GB, so that the suggestion works on most computers. */
const FALLBACK_MEMORY = 8 * 1024 ** 3;

export interface SuggestedModel {
  name: string;
  text: string;
  repository: string;
  file: string;
  size: number;
  url: string;
}

const qwen = (size: string, file: string, bytes: number, text: string): SuggestedModel => ({
  name: `Qwen3 ${size}`, text, file, repository: `Qwen/Qwen3-${size}-GGUF`, size: bytes,
  url: `https://huggingface.co/Qwen/Qwen3-${size}-GGUF/resolve/main/${file}?download=true`,
});

/** From small to large. All are published by Qwen under the Apache 2.0 license. */
export const SUGGESTED_MODELS: SuggestedModel[] = [
  qwen('0.6B', 'Qwen3-0.6B-Q8_0.gguf', 639446688, 'Very small. Good for a quick try, but it makes many mistakes.'),
  qwen('4B', 'Qwen3-4B-Q4_K_M.gguf', 2497280256, 'Good for everyday questions on most computers.'),
  qwen('8B', 'Qwen3-8B-Q4_K_M.gguf', 5027783488, 'Better answers. Needs more memory and time.'),
];

/** The best model that leaves enough memory for other programs, and a smaller one. */
export function suggestModels(memory = 0): SuggestedModel[] {
  const room = (memory || FALLBACK_MEMORY) * 0.35;
  const best = Math.max(0, SUGGESTED_MODELS.filter(({ size }) => size <= room).length - 1);
  return SUGGESTED_MODELS.slice(Math.max(0, best - 1), best + 1).reverse();
}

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
