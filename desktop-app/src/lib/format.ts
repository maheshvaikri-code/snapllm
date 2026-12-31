// Numbers as people read them

/** 45 s / 12 min / 3 h 5 min / 2 d 4 h */
export const duration = (seconds: number): string => {
  const total = Math.max(0, Math.floor(seconds));
  const minutes = Math.floor(total / 60);
  const hours = Math.floor(minutes / 60);
  if (minutes < 1) return `${total} s`;
  if (hours < 1) return `${minutes} min`;
  if (hours < 24) return minutes % 60 ? `${hours} h ${minutes % 60} min` : `${hours} h`;
  return hours % 24 ? `${Math.floor(hours / 24)} d ${hours % 24} h` : `${Math.floor(hours / 24)} d`;
};

/** 0.3 ms / 124 ms / 1.2 s / 2 min */
export const milliseconds = (value: number): string => {
  if (value < 10) return `${Number(value.toFixed(1))} ms`;
  if (value < 1000) return `${Math.round(value)} ms`;
  if (value < 60_000) return `${(value / 1000).toFixed(1)} s`;
  return duration(value / 1000);
};

/** 8.4 tokens/s / 437 tokens/s; nothing if it is not known yet */
export const speed = (tokensPerSecond: number | undefined): string | undefined =>
  tokensPerSecond && tokensPerSecond > 0
    ? `${tokensPerSecond < 10 ? tokensPerSecond.toFixed(1) : Math.round(tokensPerSecond).toLocaleString('en-US')} tokens/s`
    : undefined;

/** 512 KB / 3.6 MB / 1.2 GB */
export const megabytes = (value: number): string => {
  if (value >= 1024) return `${(value / 1024).toFixed(1)} GB`;
  if (value >= 1) return `${value.toFixed(1)} MB`;
  return value > 0 ? `${Math.max(1, Math.round(value * 1024))} KB` : '0 MB';
};

const MODEL_TYPES: Record<string, string> = {
  llm: 'Text', embedding: 'Embeddings', ranking: 'Ranking', transcription: 'Speech to text', speech: 'Text to speech', diffusion: 'Images', vision: 'Vision',
};

export const modelType = (type: string | undefined): string => MODEL_TYPES[type ?? 'llm'] ?? 'Text';

interface Placed { server?: string; device?: string; in_memory?: boolean; gpu_layers?: number; layers?: number }

/** How much of a model is on the graphics card. 0 and 100 only if it is nothing or all. */
export const onGpuPercent = ({ gpu_layers: part, layers }: Placed): number | undefined => {
  if (part === undefined || !layers) return undefined;
  if (part <= 0) return 0;
  return part >= layers ? 100 : Math.min(Math.max(Math.round((part / layers) * 100), 1), 99);
};

export const modelPlace = (model: Placed): string => {
  if (model.server) return `Server ${model.server}`;
  if (model.in_memory === false) return 'Waiting on the disk until its next use';
  if (model.device !== 'gpu') return 'This computer, CPU';
  const percent = onGpuPercent(model) ?? 100;
  if (percent === 0) return 'This computer, partly on the GPU';  // Only the part for pictures
  return percent < 100 ? `This computer, ${percent}% on the GPU` : 'This computer, GPU';
};
