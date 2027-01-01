// Models that find documents by meaning

import { detectModelType, isProjectorFile, type ModelInfo, type ScannedModel } from './api';
import { isFirstPart, type SuggestedModel } from './firstModel';

export const SUGGESTED_EMBEDDING_MODELS: SuggestedModel[] = [
  {
    name: 'Nomic Embed Text', text: 'Small and fast. For documents in English.', repository: 'nomic-ai/nomic-embed-text-v1.5-GGUF', file: 'nomic-embed-text-v1.5.Q8_0.gguf', size: 146146432,
    url: 'https://huggingface.co/nomic-ai/nomic-embed-text-v1.5-GGUF/resolve/main/nomic-embed-text-v1.5.Q8_0.gguf?download=true',
  },
  {
    name: 'Qwen3 Embedding 0.6B', text: 'For documents in more than 100 languages. Takes longer to read them.', repository: 'Qwen/Qwen3-Embedding-0.6B-GGUF', file: 'Qwen3-Embedding-0.6B-Q8_0.gguf', size: 639150592,
    url: 'https://huggingface.co/Qwen/Qwen3-Embedding-0.6B-GGUF/resolve/main/Qwen3-Embedding-0.6B-Q8_0.gguf?download=true',
  },
];

/** The type is only known for models on this computer, so for others the name has to tell it. */
export const isEmbeddingModel = ({ id, type }: Pick<ModelInfo, 'id' | 'type'>): boolean =>
  type === 'embedding' || (id.includes('/') && detectModelType(id) === 'embedding');

/** Files in the models folder that can be loaded for documents */
export const embeddingFiles = (models: ScannedModel[]): ScannedModel[] => models.filter(({ filename, size_bytes }) =>
  size_bytes > 0 && detectModelType(filename) === 'embedding' && !isProjectorFile(filename) && isFirstPart(filename));
