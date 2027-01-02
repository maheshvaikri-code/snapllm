/**
 * SnapLLM local API client
 * TypeScript client for the SnapLLM daemon and HTTP API
 */

import { forgetContent } from './browserData';
import axios, { AxiosError } from 'axios';
import { open } from '@tauri-apps/plugin-dialog';

type BrowserLocation = Pick<Location, 'origin' | 'protocol'>;

// Tauri 2 serves the Windows webview from this host over http(s). It hosts only
// the UI assets, so it is never the API origin.
const isTauriOrigin = (origin: string): boolean => /^https?:\/\/tauri\.localhost$/.test(origin);

export const resolveApiBaseUrl = (
  configuredUrl: string | undefined,
  browserLocation: BrowserLocation | undefined,
): string => {
  if (configuredUrl) return configuredUrl;
  if (
    browserLocation
    && !isTauriOrigin(browserLocation.origin)
    && (browserLocation.protocol === 'http:' || browserLocation.protocol === 'https:')
  ) {
    return browserLocation.origin;
  }
  return 'http://localhost:6930';
};

// Browser builds use the serving origin. Tauri/custom-protocol builds fall
// back to the local CLI server unless VITE_API_URL explicitly overrides it.
let apiBaseUrl = resolveApiBaseUrl(
  import.meta.env.VITE_API_URL,
  typeof window === 'undefined' ? undefined : window.location,
);
let apiTransportBaseUrl =
  import.meta.env.DEV && !import.meta.env.VITE_API_URL ? '' : apiBaseUrl;
// In Vite development the browser talks to the UI origin, but the proxy
// forwards to the daemon. Show the actual daemon address in diagnostics so an
// offline banner never points users at the frontend port.
let apiDisplayUrl =
  import.meta.env.DEV && !import.meta.env.VITE_API_URL
    ? 'http://127.0.0.1:6930'
    : apiBaseUrl;
const apiV1 = (): string => `${apiTransportBaseUrl}/api/v1`;
let runtimeApiKey = '';
const MIN_API_KEY_LENGTH = 32;
const MAX_API_KEY_LENGTH = 4096;

type QueryFunctionInvocation = {
  queryKey: readonly unknown[];
};

const isQueryFunctionInvocation = (value: unknown): value is QueryFunctionInvocation => (
  typeof value === 'object'
  && value !== null
  && 'queryKey' in value
);

const getRuntimeHeaders = (): Record<string, string> => (
  runtimeApiKey ? { Authorization: `Bearer ${runtimeApiKey}` } : {}
);
export const getRuntimeRequestHeaders = (): Record<string, string> => getRuntimeHeaders();

/**
 * Set the API key used for subsequent requests in this renderer session.
 *
 * The key is held in memory only. It is not written to config, storage, URLs,
 * logs, or error messages.
 */
export const setRuntimeApiKey = (apiKey: string): void => {
  const validationError = getRuntimeApiKeyValidationError(apiKey);
  if (validationError) {
    throw new TypeError(validationError);
  }
  runtimeApiKey = apiKey;
};

/** Return the in-memory key for the local Settings UI only. */
export const getRuntimeApiKey = (): string => runtimeApiKey;

export const getRuntimeApiKeyValidationError = (apiKey: string): string | null => {
  if (apiKey.length === 0) {
    return null;
  }
  if (apiKey.length < MIN_API_KEY_LENGTH || apiKey.length > MAX_API_KEY_LENGTH) {
    return `API key must be ${MIN_API_KEY_LENGTH}-${MAX_API_KEY_LENGTH} characters.`;
  }
  if (!/^[\x21-\x7E]+$/.test(apiKey)) {
    return 'API key must contain visible ASCII characters only, without spaces.';
  }
  return null;
};

// ============================================================================
// Model Type Detection (mirrors server-side logic)
// ============================================================================

export type ModelType = 'llm' | 'embedding' | 'ranking' | 'speech' | 'diffusion' | 'vision' | 'video' | 'unknown';

/**
 * Detect model type from file path (client-side, mirrors server logic). Only a guess for
 * models with embeddings and ranking: the server reads what the file says.
 */
export function detectModelType(filePath: string): ModelType {
  // File name only, like the server: a parent folder such as
  // ".../stable-diffusion/" must not reclassify the models inside it.
  const lowerPath = (filePath.split(/[/\\]/).pop() ?? '').toLowerCase();

  // Diffusion model indicators
  if (
    lowerPath.includes('stable-diffusion') ||
    lowerPath.includes('sd_') ||
    lowerPath.includes('sd1') ||
    lowerPath.includes('sd2') ||
    lowerPath.includes('sdxl') ||
    lowerPath.includes('flux') ||
    lowerPath.includes('unet') ||
    lowerPath.endsWith('.safetensors')
  ) {
    return 'diffusion';
  }

  // Video model indicators
  if (['wan2', 'cogvideo', 'animatediff', 'ti2v', 't2v'].some((name) => lowerPath.includes(name))) {
    return 'video';
  }

  // Vision/Multimodal model indicators
  if (
    lowerPath.includes('llava') ||
    lowerPath.includes('qwen-vl') ||
    lowerPath.includes('qwen2-vl') ||
    lowerPath.includes('qwen2.5-vl') ||
    lowerPath.includes('qwen3-vl') ||
    lowerPath.includes('internvl') ||
    lowerPath.includes('moondream') ||
    lowerPath.includes('bakllava') ||
    lowerPath.includes('minicpm-v')
  ) {
    return 'vision';
  }

  if (lowerPath.includes('rerank')) return 'ranking';
  if (/(^|[-_.])(asr|tts|soprano)[-_.]/.test(lowerPath)) return 'speech';
  if (/embed|(^|[-_.])(bge|gte|e5|minilm)[-_.]/.test(lowerPath)) return 'embedding';

  // Default to LLM for .gguf files
  if (lowerPath.endsWith('.gguf')) {
    return 'llm';
  }

  return 'unknown';
}

/** A vision projector is a companion file, not a model that can be loaded alone. */
export function isProjectorFile(filePath: string): boolean {
  return (filePath.split(/[/\\]/).pop() ?? '').toLowerCase().includes('mmproj');
}

// Axios instance with default config
export const api = axios.create({
  baseURL: apiV1(),
  headers: {
    'Content-Type': 'application/json',
  },
  timeout: 300000, // 5 minutes
});

/** For the desktop app, whose server may use http:// or https:// */
export const setServerAddress = (address: string): void => {
  // One that was chosen for this build stays, and Vite forwards requests itself
  if (import.meta.env.VITE_API_URL || import.meta.env.MODE === 'development') return;
  apiBaseUrl = address;
  apiTransportBaseUrl = address;
  apiDisplayUrl = address;
  api.defaults.baseURL = apiV1();
};

api.interceptors.request.use((config) => {
  if (runtimeApiKey) {
    config.headers.set('Authorization', `Bearer ${runtimeApiKey}`);
  }
  return config;
});

let bootstrapPromise: Promise<boolean> | null = null;
export const bootstrapRuntimeApiKey = async (): Promise<boolean> => {
  if (!bootstrapPromise) {
    bootstrapPromise = fetch(`${apiTransportBaseUrl}/api/v1/auth/bootstrap`, {
      headers: { Accept: 'application/json' },
      cache: 'no-store',
    })
      .then(async (response) => {
        if (!response.ok) return false;
        const payload = await response.json() as { api_key?: string };
        if (!payload.api_key) return false;
        setRuntimeApiKey(payload.api_key);
        return true;
      })
      .catch(() => false)
      .finally(() => { bootstrapPromise = null; });
  }
  return bootstrapPromise;
};

api.interceptors.response.use(undefined, async (error: AxiosError) => {
  const request = error.config as (AxiosError['config'] & { _bootstrapRetry?: boolean }) | undefined;
  if (error.response?.status !== 401 || !request || request._bootstrapRetry || request.url?.includes('/auth/bootstrap')) {
    return Promise.reject(error);
  }
  if (!await bootstrapRuntimeApiKey()) return Promise.reject(error);
  request._bootstrapRetry = true;
  return api.request(request);
});

// ============================================================================
// Types matching the SnapLLM local API schemas
// ============================================================================

export interface HealthResponse {
  status: string;
  version: string;
  timestamp: string;
}

export interface ModelInfo {
  id: string;
  name: string;
  active: boolean;
  type?: 'llm' | 'embedding' | 'ranking' | 'transcription' | 'speech' | 'diffusion' | 'vision';  // Model type
  domain?: string;
  engine?: string;
  strategy?: string;
  device?: string;
  /** Parts of the model on the graphics card, of all its parts */
  gpu_layers?: number;
  layers?: number;
  /** False after the model made room for another one, until its next use */
  in_memory?: boolean;
  /** Set if the model runs on another server */
  server?: string;
  status?: string;
  ram_usage_mb?: number;
  load_time_ms?: number;
  cache_size_gb?: number;
  requests_per_hour?: number;
  avg_latency_ms?: number;
  throughput_toks?: number;
  loaded_at?: string;
}

export interface ModelListResponse {
  status: string;
  models: ModelInfo[];
  count: number;
  current_model: string | null;
}

export interface ModelLoadRequest {
  model_id: string;
  file_path: string;
  strategy?: string;
  cache_only?: boolean;
  domain?: string;
  model_type?: 'auto' | 'llm' | 'diffusion' | 'vision';  // Model type for routing
  // Multi-file model paths (for SD3, FLUX, Wan2)
  vae_path?: string;
  t5xxl_path?: string;
  clip_l_path?: string;
  clip_g_path?: string;
  clip_vision_path?: string;
  high_noise_model_path?: string;
  // Second file of vision and speech models
  mmproj_path?: string;
  offload_to_cpu?: boolean;
}

export interface ModelLoadResponse {
  status: string;
  message: string;
  model: string;
  load_time_ms: number;
  cache_only: boolean;
}

export interface ModelSwitchRequest {
  name: string;
}

export interface ModelSwitchResponse {
  status: string;
  message: string;
  model: string;
  switch_time_ms: number;
}

export interface GenerateRequest {
  prompt: string;
  max_tokens?: number;
  model?: string;
  temperature?: number;
  top_p?: number;
  stream?: boolean;
  use_context_cache?: boolean; // vPID L2: Enable context KV cache
}

export interface GenerateResponse {
  status: string;
  prompt: string;
  generated_text: string;
  model: string;
  max_tokens: number;
  generation_time_s: number;
  tokens_per_second: number;
}

export interface BatchChatMessage {
  role: 'system' | 'user' | 'assistant';
  content: string;
}

export interface BatchItemRequest {
  prompt?: string;
  messages?: BatchChatMessage[];
  system_prompt?: string;
  max_tokens?: number;
  temperature?: number;
  top_p?: number;
  top_k?: number;
  repeat_penalty?: number;
}

export interface BatchGenerateRequest {
  prompts?: string[];           // Legacy format
  items?: BatchItemRequest[];   // New parallel format with per-prompt params
  max_tokens?: number;
  temperature?: number;
  top_p?: number;
  top_k?: number;
  repeat_penalty?: number;
  model?: string;
}

export interface BatchResultItem {
  index: number;
  prompt: string;
  generated_text: string;
  tokens_generated: number;
  latency_ms: number;
  success: boolean;
  error?: string;
}

export interface BatchGenerateResponse {
  status: string;
  results: BatchResultItem[];
  model: string;
  total_prompts: number;
  successful: number;
  total_time_s: number;
  avg_time_per_prompt_s: number;
  parallel_sequences: number;
}

export interface StreamMessage {
  role: 'system' | 'user' | 'assistant' | 'tool';
  content: string | Array<{ type: 'text'; text: string } | { type: 'image_url'; image_url: { url: string } }>;
  tool_calls?: Array<{ id: string; type: 'function'; function: { name: string; arguments: string } }>;
  tool_call_id?: string;
}

export interface StreamRequest {
  prompt?: string;  // Legacy: single prompt (will be wrapped as user message)
  messages?: StreamMessage[];  // Preferred: full conversation history for context caching
  tools?: Tool[];
  max_tokens?: number;
  model?: string;
  use_context_cache?: boolean; // vPID L2
  temperature?: number;
  top_p?: number;
  top_k?: number;
  repeat_penalty?: number;
  presence_penalty?: number;
  frequency_penalty?: number;
  seed?: number;
  stop?: string[];
  enable_thinking?: boolean;
  thinking_budget_tokens?: number;
  /** Id of a collection of documents that the answer should use */
  collection?: string;
  /** Do not take a saved answer */
  fresh?: boolean;
}

export interface StreamToken {
  token: string;
  index: number;
  finish_reason: string | null;
  cache_hit?: boolean;  // Part of the chat was still loaded
  saved_reply?: boolean;  // No model was asked
}

export interface ErrorResponse {
  detail?: string;
  error?: {
    message?: string;
    type?: string;
    code?: number;
  };
}

export interface CacheStats {
  model_id: string;
  processing_hits: number;
  processing_misses: number;
  processing_hit_rate: number;
  generation_hits: number;
  generation_misses: number;
  generation_hit_rate: number;
  estimated_speedup: number;
  memory_usage_mb: number;
  workspace_total_mb?: number;
  workspace_used_mb?: number;
  tensor_cache_used_mb?: number;
  tensor_cache_budget_mb?: number;
  tensor_cache_utilization?: number;
  tensor_cache_hit_rate?: number;
  cached_tensor_count?: number;
}

export interface CacheStatsResponse {
  status: string;
  models: CacheStats[];
  total_memory_mb?: number;
  summary?: {
    total_models: number;
    current_model: string;
    total_memory_mb: number;
    total_cache_hits: number;
    total_cache_misses: number;
    global_hit_rate: number;
    total_reads: number;
    total_writes: number;
    total_bytes_read_mb: number;
    total_bytes_written_mb: number;
    average_speedup: number;
  };
}

// ============================================================================
// Health & Server Status
// ============================================================================

export const getHealth = async (): Promise<HealthResponse> => {
  const { data } = await api.get('/health', {
    baseURL: apiTransportBaseUrl, // Health is at root
    timeout: 5000,
  });
  return data;
};

// ============================================================================
// Model Management
// ============================================================================

export type ModelTypeFilter = 'llm' | 'diffusion' | 'vision' | 'text' | 'sd' | 'image';

export const listModels = async (
  typeFilterOrQueryContext?: ModelTypeFilter | QueryFunctionInvocation
): Promise<ModelListResponse> => {
  const typeFilter = isQueryFunctionInvocation(typeFilterOrQueryContext)
    ? undefined
    : typeFilterOrQueryContext;
  const params = typeFilter ? { type: typeFilter } : {};
  const { data } = await api.get('/models/', { params });
  return data;
};

// Convenience functions for specific model types
export const listLLMModels = async (): Promise<ModelListResponse> => listModels('llm');
export const listDiffusionModels = async (): Promise<ModelListResponse> => listModels('diffusion');
export const listVisionModels = async (): Promise<ModelListResponse> => listModels('vision');

export const loadModel = async (request: ModelLoadRequest): Promise<ModelLoadResponse> => {
  const { data } = await api.post('/models/load', request, {
    timeout: 600000, // 10 minutes
  });
  return data;
};

export const switchModel = async (request: ModelSwitchRequest): Promise<ModelSwitchResponse> => {
  const { data } = await api.post('/models/switch', request);
  return data;
};

// ============================================================================
// Text Generation
// ============================================================================

export const generateText = async (request: GenerateRequest): Promise<GenerateResponse> => {
  const { data } = await api.post('/generate', request);
  return data;
};

export const generateBatch = async (request: BatchGenerateRequest): Promise<BatchGenerateResponse> => {
  const { data } = await api.post('/generate/batch', request);
  return data;
};

// ============================================================================
// Image Generation
// ============================================================================

export interface ImageGenerateRequest {
  prompt: string;
  negative_prompt?: string;
  model?: string;
  use_context_cache?: boolean; // vPID L2
  width?: number;
  height?: number;
  steps?: number;
  cfg_scale?: number;
  seed?: number;
}

export interface ImageGenerateResponse {
  status: string;
  images: string[];
  prompt: string;
  model: string;
  generation_time_s: number;
  seed: number;
  width: number;
  height: number;
}

export const generateImage = async (request: ImageGenerateRequest): Promise<ImageGenerateResponse> => {
  const { data } = await api.post('/diffusion/generate', request, {
    timeout: 600000, // 10 minutes for image generation
  });
  return data;
};

/**
 * Download a protected server asset with the in-memory API key and expose it
 * as a renderer-local blob URL. Callers own the returned URL and must revoke it.
 */
export const fetchProtectedAsset = async (sourceUrl: string): Promise<string> => {
  const trustedBase = new URL(apiBaseUrl);
  const parsedUrl = new URL(sourceUrl, trustedBase);
  if (
    parsedUrl.origin !== trustedBase.origin
    || !/^\/api\/v1\/images\/[^/]+\.png$/.test(parsedUrl.pathname)
  ) {
    throw new TypeError('Protected asset URL is outside the SnapLLM image endpoint');
  }
  let requestUrl = parsedUrl.toString();
  if (import.meta.env.DEV && !import.meta.env.VITE_API_URL) {
    requestUrl = parsedUrl.pathname;
  }
  const response = await axios.get<Blob>(requestUrl, {
    baseURL: apiTransportBaseUrl,
    headers: getRuntimeHeaders(),
    responseType: 'blob',
    timeout: 300000,
  });
  return URL.createObjectURL(response.data);
};

export interface DiffusionModel {
  id: string;
  name: string;
  type: string;
  subtype: string;
  path: string;
  size_bytes: number;
  size_gb: number;
  status: string;
}

export interface DiffusionModelsResponse {
  status: string;
  models: DiffusionModel[];
  count: number;
}

// Note: listDiffusionModels is defined above using the unified /models?type=diffusion endpoint

// Vision (multimodal) generation
export interface VisionRequest {
  model: string;
  images: string[]; // base64 encoded images (array)
  prompt: string;
  max_tokens?: number;
  temperature?: number;
  top_p?: number;
  top_k?: number;
  repeat_penalty?: number;
}

export interface VisionResponse {
  status: string;
  response: string;
  model: string;
  generation_time_s: number;
  tokens_per_second: number;
}

export const generateVision = async (request: VisionRequest): Promise<VisionResponse> => {
  const { data } = await api.post('/vision/generate', request, {
    timeout: 300000,
  });
  return data;
};

// Speech
export interface Transcription {
  text: string;
  /** Only if times were asked for */
  segments?: Array<{ start: number; end: number; text: string }>;
}

/** Sends a request that axios cannot send well: with a stream or a file as its reply */
const postRaw = async (path: string, body: BodyInit, headers: Record<string, string>, signal?: AbortSignal): Promise<Response> => {
  const send = () => fetch(`${apiTransportBaseUrl}${path}`, { method: 'POST', body, signal, headers: { ...headers, ...getRuntimeHeaders() } });
  let response = await send();
  if (response.status === 401 && await bootstrapRuntimeApiKey()) response = await send();
  if (!response.ok) {
    const reply = await response.json().catch(() => null) as { error?: { message?: string } } | null;
    throw new Error(reply?.error?.message || `The server answered with status ${response.status}`);
  }
  return response;
};

/** `onText` gets the text while it is written, unless times are wanted. */
export const transcribe = async (request: {
  model: string; file: Blob; name: string; language: string; prompt: string; withTimes: boolean; signal?: AbortSignal;
  onText: (text: string) => void;
}): Promise<Transcription> => {
  const form = new FormData();
  form.append('model', request.model);
  if (request.language) form.append('language', request.language);
  if (request.prompt) form.append('prompt', request.prompt);
  if (request.withTimes) form.append('response_format', 'verbose_json');
  else form.append('stream', 'true');
  form.append('file', request.file, request.name);
  const response = await postRaw('/v1/audio/transcriptions', form, {}, request.signal);
  if (request.withTimes) return response.json();

  const reader = response.body!.getReader();
  const decoder = new TextDecoder();
  let waiting = '';
  for (;;) {
    const { done, value } = await reader.read();
    if (done) throw new Error('The connection ended too early');
    waiting += decoder.decode(value, { stream: true });
    const lines = waiting.split('\n');
    waiting = lines.pop()!;
    for (const line of lines.filter((entry) => entry.startsWith('data: '))) {
      const event = JSON.parse(line.slice(6));
      if (event.type === 'transcript.text.delta') request.onText(event.delta);
      else if (event.type === 'transcript.text.done') return { text: event.text };
      else if (event.error) throw new Error(event.error.message);
    }
  }
};

export const speakText = async (request: { model: string; input: string; language: string; signal?: AbortSignal }): Promise<Blob> => {
  const { signal, language, ...body } = request;
  const response = await postRaw(
    '/v1/audio/speech', JSON.stringify({ ...body, response_format: 'wav', ...(language ? { language } : {}) }),
    { 'Content-Type': 'application/json' }, signal,
  );
  return response.blob();
};

// ============================================================================
// SSE Streaming (Server-Sent Events)
// Uses /v1/chat/completions with stream: true
// ============================================================================

export class StreamingClient {
  private abortController: AbortController | null = null;
  private onTokenCallback: ((token: StreamToken) => void) | null = null;
  private onErrorCallback: ((error: Error) => void) | null = null;
  private onCompleteCallback: (() => void) | null = null;
  private totalTokens: number = 0;
  private isActive: boolean = false;

  connect(
    request: StreamRequest,
    onToken: (token: StreamToken) => void,
    onError: (error: Error) => void,
    onComplete: () => void,
    onSources?: (sources: FoundPassage[]) => void,
    onCallParts?: (parts: Array<{ index?: number; id?: string; function?: { name?: string; arguments?: string } }>) => void,
  ): void {
    this.onTokenCallback = onToken;
    this.onErrorCallback = onError;
    this.onCompleteCallback = onComplete;
    this.totalTokens = 0;
    this.isActive = true;

    // Create abort controller for cancellation
    this.abortController = new AbortController();

    // Use fetch with SSE for streaming via /v1/chat/completions
    const streamUrl = `${apiTransportBaseUrl}/v1/chat/completions`;

    console.log('[StreamingClient] Starting SSE stream to', streamUrl);

    // Build messages array: prefer explicit messages, fallback to wrapping prompt
    const messages = request.messages || [{ role: 'user' as const, content: request.prompt || '' }];

    fetch(streamUrl, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'Accept': 'text/event-stream',
        ...(request.fresh ? { 'Cache-Control': 'no-cache' } : {}),
        ...getRuntimeHeaders(),
      },
      body: JSON.stringify({
        ...(request.model ? { model: request.model } : {}),
        messages,
        max_tokens: request.max_tokens || 512,
        ...(request.temperature !== undefined ? { temperature: request.temperature } : {}),
        ...(request.top_p !== undefined ? { top_p: request.top_p } : {}),
        ...(request.top_k !== undefined ? { top_k: request.top_k } : {}),
        ...(request.repeat_penalty !== undefined ? { repeat_penalty: request.repeat_penalty } : {}),
        ...(request.presence_penalty !== undefined ? { presence_penalty: request.presence_penalty } : {}),
        ...(request.frequency_penalty !== undefined ? { frequency_penalty: request.frequency_penalty } : {}),
        ...(request.seed !== undefined ? { seed: request.seed } : {}),
        ...(request.stop && request.stop.length > 0 ? { stop: request.stop } : {}),
        ...(request.enable_thinking !== undefined
          ? { chat_template_kwargs: { enable_thinking: request.enable_thinking } }
          : {}),
        ...(request.thinking_budget_tokens !== undefined
          ? { thinking: { type: request.enable_thinking ? 'enabled' : 'disabled', budget_tokens: request.thinking_budget_tokens } }
          : {}),
        ...(request.collection ? { collection: request.collection } : {}),
        ...(request.tools?.length ? {
          tools: request.tools.map(({ name, description, parameters }) => ({ type: 'function', function: { name, description, parameters } })),
        } : {}),
        stream: true,
        use_context_cache: request.use_context_cache ?? true,  // Enable by default
      }),
      signal: this.abortController.signal,
    })
      .then(async (response) => {
        if (!response.ok) {
          let detail = '';
          try {
            const payload = await response.clone().json() as { error?: { message?: string } | string; message?: string };
            detail = typeof payload.error === 'string'
              ? payload.error
              : payload.error?.message || payload.message || '';
          } catch {
            // Some proxies return an empty body for validation failures.
          }
          throw new Error(`HTTP ${response.status}: ${detail || response.statusText}`);
        }

        const reader = response.body?.getReader();
        if (!reader) {
          throw new Error('No response body reader available');
        }

        const decoder = new TextDecoder();
        let buffer = '';

        while (this.isActive) {
          const { done, value } = await reader.read();

          if (done) {
            console.log('[StreamingClient] Stream ended');
            break;
          }

          buffer += decoder.decode(value, { stream: true });

          // Process SSE events (data: {...}\n\n format)
          const lines = buffer.split('\n');
          buffer = lines.pop() || ''; // Keep incomplete line in buffer

          for (const line of lines) {
            if (line.startsWith('data: ')) {
              const data = line.slice(6).trim();

              if (data === '[DONE]') {
                console.log('[StreamingClient] Received [DONE]');
                this.isActive = false;
                this.onCompleteCallback?.();
                return;
              }

              try {
                const parsed = JSON.parse(data);

                if (parsed.error) {
                  this.isActive = false;
                  this.onErrorCallback?.(new Error(parsed.error.message || 'Generation failed'));
                  return;
                }

                if (parsed.sources) onSources?.(parsed.sources);

                // OpenAI format: choices[0].delta.content
                const content = parsed.choices?.[0]?.delta?.content;
                const finishReason = parsed.choices?.[0]?.finish_reason;

                const parts = parsed.choices?.[0]?.delta?.tool_calls;
                if (parts) onCallParts?.(parts);

                if (content) {
                  this.totalTokens++;
                  this.onTokenCallback?.({
                    token: content,
                    index: this.totalTokens,
                    finish_reason: finishReason || null,
                    cache_hit: parsed.x_mcb_cache_hit,
                    saved_reply: parsed.saved_reply,
                  });
                }

                if (finishReason === 'stop') {
                  console.log('[StreamingClient] Finish reason: stop');
                  this.isActive = false;
                  this.onCompleteCallback?.();
                  return;
                }
              } catch (parseError) {
                console.warn('[StreamingClient] Parse error:', handleApiError(parseError));
              }
            }
          }
        }

        // Stream completed
        if (this.isActive) {
          this.onCompleteCallback?.();
        }
      })
      .catch((error) => {
        if (error.name === 'AbortError') {
          console.log('[StreamingClient] Stream aborted by user');
        } else {
          console.error('[StreamingClient] Stream error:', handleApiError(error));
          this.onErrorCallback?.(error);
        }
      });
  }

  close(): void {
    this.isActive = false;
    if (this.abortController) {
      this.abortController.abort();
      this.abortController = null;
    }
  }

  isConnected(): boolean {
    return this.isActive;
  }
}

// ============================================================================
// Error Handling
// ============================================================================

export const handleApiError = (error: unknown): string => {
  if (axios.isAxiosError(error)) {
    const axiosError = error as AxiosError<ErrorResponse>;

    if (axiosError.response?.data?.detail) {
      return axiosError.response.data.detail;
    }
    if (axiosError.response?.data?.error?.message) {
      return axiosError.response.data.error.message;
    }

    if (axiosError.response?.status === 404) {
      return 'API endpoint not found. Is the server running?';
    }

    if (axiosError.response?.status === 401) {
      return 'Authentication required. Enter the API key in Server Settings.';
    }

    if (axiosError.response?.status === 500) {
      return 'Internal server error. Check server logs.';
    }

    if (axiosError.code === 'ECONNREFUSED') {
      return 'Cannot connect to the SnapLLM daemon. Open SnapLLM Desktop or start `snapllm --daemon --port 6930`.';
    }

    if (axiosError.code === 'ETIMEDOUT') {
      return 'Request timed out.';
    }

    return axiosError.message || 'Unknown error';
  }

  return String(error);
};

// ============================================================================
// File Dialog Utilities (Tauri)
// ============================================================================

// Check if running in Tauri environment
export const isTauriAvailable = (): boolean => {
  return typeof window !== 'undefined'
    && ('__TAURI_INTERNALS__' in window || '__TAURI__' in window || globalThis.location?.protocol === 'tauri:' || globalThis.location?.protocol === 'asset:');
};

export const selectModelFile = async (): Promise<string | null> => {
  if (!isTauriAvailable()) {
    console.warn('[selectModelFile] Tauri not available - use manual path entry');
    return null;
  }

  try {
    const selected = await open({
      multiple: false,
      filters: [{
        name: 'Models',
        extensions: ['gguf', 'safetensors']
      }],
      title: 'Select Model File'
    });

    if (Array.isArray(selected)) {
      return selected[0] || null;
    }
    return selected;
  } catch (error) {
    console.error('[selectModelFile] Error:', handleApiError(error));
    return null;
  }
};

// Model info from folder scan
export interface ScannedModel {
  path: string;
  filename: string;
  name: string;
  size_bytes: number;
  size_gb: number;
  quantization: string;
}

export interface FolderScan {
  /** The folder does not exist */
  missing?: boolean;
  models: ScannedModel[];
  /** 0 or missing if the server does not know it */
  total_memory_bytes?: number;
}

export interface ModelDownload {
  id: string;
  repository: string;
  file: string;
  path: string;
  state: 'waiting' | 'downloading' | 'checking' | 'done' | 'failed';
  size_bytes: number;
  received_bytes: number;
  bytes_per_second: number;
  problem: string | null;
}

export interface ModelDownloads {
  available: boolean;
  /** Why no downloads are possible */
  problem: string | null;
  folder: string;
  free_bytes: number | null;
  /** Of Hugging Face, or null if no token is saved */
  account: HubAccount | null;
  downloads: ModelDownload[];
}

export interface HubAccount {
  name: string | null;
  /** The token allows more than SnapLLM needs */
  can_write: boolean;
}

export interface FoundModel {
  repository: string;
  license: string | null;
  downloads: number;
}

export interface FoundModelFiles {
  repository: string;
  license: string | null;
  needs_consent: boolean;
  /** False if this version of SnapLLM does not know this kind of model */
  supported: boolean;
  files: { file: string; size_bytes: number; parts: number; projector: boolean; suggested: boolean; fit: ModelFit | null }[];
}

/** Whether the computer of the server can run a model, and about how fast */
export interface ModelFit {
  runs_on: 'gpu' | 'partly_gpu' | 'processor' | 'too_large';
  /** Little memory is left for other programs */
  tight: boolean;
  speed: 'fast' | 'good' | 'slow' | null;
  tokens_per_second: number | null;
}

export interface ModelSuggestion {
  role: 'best' | 'faster' | 'better';
  name: string;
  text: string;
  repository: string;
  file: string;
  size_bytes: number;
  url: string;
  fit: ModelFit;
}

export interface ModelSuggestions {
  computer: { memory_bytes: number | null; gpu: { name: string; shares_memory: boolean; memory_bytes: number | null } | null };
  suggestions: ModelSuggestion[];
}

/** Chat models that fit the computer of the server, the best one first */
export const getModelSuggestions = async (): Promise<ModelSuggestions> =>
  (await api.get<ModelSuggestions>('/model-downloads/suggestions')).data;

export const getModelDownloads = async (): Promise<ModelDownloads> => (await api.get<ModelDownloads>('/model-downloads')).data;

export const searchModels = async (query: string): Promise<FoundModel[]> =>
  (await api.get<{ models: FoundModel[] }>('/model-downloads/search', { params: { query } })).data.models;

export const getModelFiles = async (repository: string): Promise<FoundModelFiles> =>
  (await api.get<FoundModelFiles>('/model-downloads/files', { params: { repository } })).data;

export const startModelDownload = async (repository: string, file: string): Promise<ModelDownload> =>
  (await api.post<{ download: ModelDownload }>('/model-downloads', { repository, file })).data.download;

export const saveHubToken = async (token: string): Promise<void> => {
  await api.post('/model-downloads/token', { token });
};

export const deleteHubToken = async (): Promise<void> => {
  await api.delete('/model-downloads/token');
};

export const removeModelDownload = async (id: string): Promise<void> => {
  await api.delete(`/model-downloads/${encodeURIComponent(id)}`);
};

/** What is in a folder on the computer of the server. A missing folder has no models. */
export const getFolderScan = async (path: string): Promise<FolderScan> => {
  try {
    const { data } = await api.post<FolderScan>('/models/scan', { path });
    return data;
  } catch (error) {
    if ((error as AxiosError).response?.status === 404) return { models: [], missing: true };
    throw error;
  }
};

// ============================================================================
// Additional API Functions (Stubs for future implementation)
// ============================================================================

export const sendChatMessage = async (params: {
  model?: string;
  messages: StreamMessage[];
  max_tokens?: number;
  temperature?: number;
  top_p?: number;
  top_k?: number;
  repeat_penalty?: number;
  presence_penalty?: number;
  frequency_penalty?: number;
  seed?: number;
  stop?: string[];
  stream?: boolean;
  use_context_cache?: boolean; // vPID L2: Enable context KV cache
  chat_template_kwargs?: { enable_thinking?: boolean };
  collection?: string;
}, fresh = false): Promise<any> => {
  const { data } = await api.post(
    '/v1/chat/completions',
    { stream: false, ...params },
    {
      baseURL: apiTransportBaseUrl,
      timeout: 300000, // 5 minutes
      headers: fresh ? { 'Cache-Control': 'no-cache' } : {},
    }
  );
  return data;
};

export const unloadModel = async (name: string): Promise<any> => {
  const encodedName = encodeURIComponent(name);
  const { data } = await api.delete(`/models/${encodedName}`);
  return data;
};

export interface ModelMetrics {
  model_name: string;
  tokens_per_second: number;
  avg_latency_ms: number;
  requests: number;
  tokens_generated: number;
  in_flight: number;
}

export interface ServerMetrics {
  total_requests: number;
  total_tokens_generated: number;
  total_errors: number;
  uptime_seconds: number;
  scheduler: { active_inferences: number; max_active_inferences: number; waiting_inferences: number };
  models: ModelMetrics[];
  /** Missing on servers before this was added */
  gpu?: {
    /** What this build can use, such as CUDA; null if only the processor */
    support: string | null;
    devices: { name: string; total_mb: number | null; free_mb: number | null }[];
  };
}

export const getServerMetrics = async (): Promise<ServerMetrics> => {
  const { data } = await api.get('/server/metrics');
  return data;
};

// Default SnapLLM workspace paths (local-only dev defaults)
const isWindows = typeof navigator !== 'undefined' && navigator.userAgent.toLowerCase().includes('windows');
const DEFAULT_WORKSPACE_PATH = import.meta.env.VITE_SNAPLLM_WORKSPACE
  || (isWindows ? 'C:/SnapLLM_Workspace' : '/tmp/SnapLLM_Workspace');
const DEFAULT_MODELS_PATH = import.meta.env.VITE_SNAPLLM_MODELS
  || (isWindows ? 'C:/Models' : '/tmp/Models');

export const getDefaultWorkspacePath = (): string => DEFAULT_WORKSPACE_PATH;
export const getDefaultModelsPath = (): string => DEFAULT_MODELS_PATH;

/** Live and saved server settings. Rejects when offline or unauthorized. */
export const getConfig = async (): Promise<ConfigResponse> => {
  const { data } = await api.get('/config');
  return data;
};

export const isAuthenticationError = (error: unknown): boolean => (
  axios.isAxiosError(error) && error.response?.status === 401
);

/** The key is right, but its role does not include the request. */
export const isPermissionError = (error: unknown): boolean => (
  axios.isAxiosError(error) && error.response?.status === 403
);

/**
 * Replace the server's API key and use the new one for this session.
 * Without an argument the server generates a random key.
 */
export const updateServerApiKey = async (apiKey?: string): Promise<string> => {
  const { data } = await api.post<{ api_key: string }>('/auth/key', apiKey ? { api_key: apiKey } : {});
  setRuntimeApiKey(data.api_key);
  return data.api_key;
};

/** Ask the server to restart itself. It answers before it goes down. */
export const requestServerRestart = async (): Promise<ServerRestartResponse> => {
  const { data } = await api.post<ServerRestartResponse>('/server/restart', {});
  return data;
};

/** Wait until a different server process answers, or give up. */
export const waitForServerRestart = async (
  previousInstanceId: string,
  { timeoutMs = 120000, intervalMs = 500 } = {},
): Promise<ConfigResponse> => {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    await new Promise((resolve) => setTimeout(resolve, intervalMs));
    try {
      const { data } = await api.get<ConfigResponse>('/config', { timeout: 3000 });
      if (data.instance_id !== previousInstanceId) return data;
    } catch (error) {
      // Connection errors are expected while the server is down.
      if (isAuthenticationError(error)) throw error;
    }
  }
  throw new Error('The server did not come back in time. Check its log, then start it again.');
};

export const getConfigRecommendations = async (): Promise<any> => {
  try {
    const { data } = await api.get('/config/recommendations');
    return data;
  } catch (error) {
    // Return default recommendations for CLI server mode
    return {
      status: 'success',
      recommended_ram_budget_mb: 16384,
      recommended_strategy: 'balanced',
      total_ram_gb: 32,
      max_concurrent_models: 4,
    };
  }
};

export const updateConfig = async (payload: ConfigUpdateRequest): Promise<ConfigUpdateResponse> => {
  const { data } = await api.post('/config', payload);
  return data;
};

// ============================================================================
// vPID L2 Context API (KV Cache Management)
// ============================================================================

export interface ContextIngestRequest {
  name?: string;
  model_id: string;
  content: string;
  metadata?: Record<string, unknown>;
}

export interface ContextIngestResponse {
  status: string;
  context_id: string;
  model_id: string;
  token_count: number;
  storage_size_mb: number;
  tier: 'hot' | 'warm' | 'cold';
  ingest_time_ms: number;
  reused?: boolean;  // The same text was ingested before
  saved?: boolean;   // Survives a restart
  message: string;
}

export interface Context {
  id: string;  // Mapped from context_id
  context_id?: string;  // Original from API
  model_id: string;
  name?: string;
  token_count: number;
  storage_size_mb?: number;
  memory_mb?: number;  // Alternative field name from API
  tier: 'hot' | 'warm' | 'cold';
  created_at?: string;
  last_accessed?: string;
  access_count?: number;
  status?: string;
  saved?: boolean;
  metadata?: Record<string, unknown>;
}

export interface ContextListResponse {
  status: string;
  contexts: Context[];
  count: number;
  /** Only there if some cannot be opened. */
  unreadable?: number;
  total_size_mb: number;
  tier_distribution: {
    hot: number;
    warm: number;
    cold: number;
  };
}

export interface ContextQueryRequest {
  query: string;
  max_tokens?: number;
  temperature?: number;
  top_p?: number;
  top_k?: number;
  repeat_penalty?: number;
  chat_template_kwargs?: { enable_thinking?: boolean };
}

export interface ContextQueryResponse {
  status: string;
  context_id: string;
  response: string;
  finish_reason?: 'stop' | 'length';
  cut_off_by?: 'max_tokens' | 'context_size' | null;
  cache_hit: boolean;
  usage: {
    context_tokens: number;
    query_tokens: number;
    generated_tokens: number;
    total_tokens: number;
  };
  latency_ms: number;
  total_time_ms: number;
  speedup: string;
}

// A conversation the server keeps in memory for the next message
export interface ChatSessionInfo {
  model_id: string;
  token_count: number;
  context_size: number;
  in_use: boolean;
}

export interface ContextStatsResponse {
  status: string;
  total_contexts: number;
  total_size_mb: number;
  cache_hits: number;
  cache_misses: number;
  hit_rate: number;
  avg_query_latency_ms: number;
  tier_stats: {
    hot: { count: number; size_mb: number };
    warm: { count: number; size_mb: number };
    cold: { count: number; size_mb: number };
  };
  memory_usage: {
    gpu_mb: number;
    cpu_mb: number;
    disk_mb: number;
  };
  chat_sessions: ChatSessionInfo[];
}

export interface ContextTierChangeResponse {
  status: string;
  message: string;
  current_tier: string;
}

// Ingest a context (pre-compute KV cache) - O(n^2) operation
export const ingestContext = async (request: ContextIngestRequest): Promise<ContextIngestResponse> => {
  const { data } = await api.post('/contexts/ingest', request, { timeout: 600000 }); // 10 min timeout for large docs
  return data;
};

// List all contexts
export const listContexts = async (tier?: string, model_id?: string): Promise<ContextListResponse> => {
  const params = new URLSearchParams();
  if (tier) params.append('tier', tier);
  if (model_id) params.append('model_id', model_id);
  const { data } = await api.get(`/contexts${params.toString() ? '?' + params.toString() : ''}`);

  // Map context_id to id for UI compatibility
  if (data.contexts) {
    data.contexts = data.contexts.map((ctx: any) => ({
      ...ctx,
      id: ctx.context_id || ctx.id,
      storage_size_mb: ctx.storage_size_mb ?? ctx.memory_mb,
    }));
  }

  return data;
};

// Get a specific context
export const getContext = async (contextId: string): Promise<Context> => {
  const { data } = await api.get(`/contexts/${encodeURIComponent(contextId)}`);
  return data.context;
};

// Query with cached context - O(1) lookup + O(q^2) for query only
export const queryContext = async (contextId: string, request: ContextQueryRequest): Promise<ContextQueryResponse> => {
  const { data } = await api.post(`/contexts/${encodeURIComponent(contextId)}/query`, request);
  return data;
};

// Delete a context
export const deleteContext = async (contextId: string): Promise<{ status: string; message: string }> => {
  const { data } = await api.delete(`/contexts/${encodeURIComponent(contextId)}`);
  return data;
};

// Promote context to hot tier (GPU)
export const promoteContext = async (contextId: string): Promise<ContextTierChangeResponse> => {
  const { data } = await api.post(`/contexts/${encodeURIComponent(contextId)}/promote`, { tier: 'hot' });
  return data;
};

// Demote context to cold tier (disk)
export const demoteContext = async (contextId: string): Promise<ContextTierChangeResponse> => {
  const { data } = await api.post(`/contexts/${encodeURIComponent(contextId)}/demote`, { tier: 'cold' });
  return data;
};

// Get context statistics
export const getContextStats = async (): Promise<ContextStatsResponse> => {
  const { data } = await api.get('/contexts/stats');
  // Transform API response to match frontend interface
  const stats = data.stats || data;
  const tiering = data.tiering_summary || {};
  return {
    status: data.status || 'success',
    total_contexts: stats.total_contexts || 0,
    // Loaded contexts, plus those that are only on disk
    total_size_mb: (stats.total_memory_mb || 0) + (stats.cold_memory_mb || 0),
    cache_hits: stats.cache_hits || 0,
    cache_misses: stats.cache_misses || 0,
    hit_rate: stats.hit_rate || 0,
    avg_query_latency_ms: stats.avg_query_latency_ms || 0,
    tier_stats: {
      hot: { count: tiering.hot_tier?.contexts || stats.hot_contexts || 0, size_mb: tiering.hot_tier?.memory_mb || stats.hot_memory_mb || 0 },
      warm: { count: tiering.warm_tier?.contexts || stats.warm_contexts || 0, size_mb: tiering.warm_tier?.memory_mb || stats.warm_memory_mb || 0 },
      cold: { count: tiering.cold_tier?.contexts || stats.cold_contexts || 0, size_mb: tiering.cold_tier?.memory_mb || stats.cold_memory_mb || 0 },
    },
    memory_usage: {
      gpu_mb: tiering.hot_tier?.memory_mb || stats.hot_memory_mb || 0,
      cpu_mb: tiering.warm_tier?.memory_mb || stats.warm_memory_mb || 0,
      disk_mb: tiering.cold_tier?.memory_mb || stats.cold_memory_mb || 0,
    },
    chat_sessions: data.chat_sessions || [],
  };
};

// ============================================================================
// Config
// ============================================================================

export interface ConfigFeatures {
  llm?: boolean;
  diffusion?: boolean;
  vision?: boolean;
  video?: boolean;
}

export type CachePrecision = 'fp16' | 'fp8' | 'fp4';

export interface ConfigValues {
  host: string;
  port: number;
  workspace_root: string;
  default_models_path?: string;
  cors_enabled?: boolean;
  timeout_seconds?: number;
  max_concurrent_requests?: number;
  max_active_inferences?: number;
  max_models?: number;
  default_ram_budget_mb?: number;
  default_strategy?: string;
  enable_gpu?: boolean;
  cache_precision?: CachePrecision;
  chat_context_size?: number;
  parallel_chats?: number;
  batch_parallel?: number;
  cloud_providers?: boolean;
  chat_memory?: number;
  context_compaction?: boolean;
  guess_ahead?: boolean;
  save_replies?: boolean;
  saved_replies_minutes?: number;
  saved_replies_mb?: number;
  compaction_percent?: number;
}

/** Top-level values are in effect now; `saved` may still wait for a restart. */
export interface ConfigResponse extends ConfigValues {
  status: string;
  config_path?: string;
  features?: ConfigFeatures;
  saved?: ConfigValues;
  instance_id?: string;
  restart_required_fields?: string[];
  restart_supported?: boolean;
  /** Settings fixed by command-line options of the running server. */
  launch_managed_fields?: string[];
  auth?: { required: boolean; source: 'none' | 'environment' | 'generated' };
  /** The certificate of the server, or null if it answers http:// */
  https?: { starts_at: number; ends_at: number; names: string[]; problem: string | null } | null;
  /** Folders in which the server cannot save anything. `user` is the number of its account, or null on Windows */
  cannot_write?: Array<{ what: 'settings' | 'data'; path: string; user: number | null }>;
}

export interface ServerRestartResponse {
  status: string;
  instance_id: string;
  host: string;
  port: number;
}

export interface ConfigUpdateRequest {
  server?: {
    host?: string;
    port?: number;
    cors_enabled?: boolean;
    timeout_seconds?: number;
    max_concurrent_requests?: number;
    max_active_inferences?: number;
  };
  workspace?: {
    workspace_root?: string;
    default_models_path?: string;
  };
  runtime?: {
    max_models?: number;
    default_ram_budget_mb?: number;
    default_strategy?: string;
    enable_gpu?: boolean;
    cache_precision?: CachePrecision;
    chat_context_size?: number;
    parallel_chats?: number;
    batch_parallel?: number;
    cloud_providers?: boolean;
    chat_memory?: number;
    context_compaction?: boolean;
    guess_ahead?: boolean;
    save_replies?: boolean;
    saved_replies_minutes?: number;
    saved_replies_mb?: number;
    compaction_percent?: number;
  };
  // Flat keys (supported by backend for convenience)
  host?: string;
  port?: number;
  cors_enabled?: boolean;
  timeout_seconds?: number;
  max_concurrent_requests?: number;
  max_active_inferences?: number;
  workspace_root?: string;
  default_models_path?: string;
  max_models?: number;
  default_ram_budget_mb?: number;
  default_strategy?: string;
  enable_gpu?: boolean;
}

export interface ConfigUpdateResponse {
  status: string;
  updated_fields: string[];
  restart_required: boolean;
  restart_required_fields: string[];
  config_path?: string;
}

export const getApiBaseUrl = (): string => apiDisplayUrl;
export const getApiTransportBaseUrl = (): string => apiTransportBaseUrl;
export const getApiVersion = (): string => 'v1';

export default api;

// ============================================================================
// Named API Keys & Usage
// ============================================================================

export interface UsageAmount {
  requests: number;
  input_tokens: number;
  /** Part of the input that was still loaded */
  cached_tokens: number;
  output_tokens: number;
  total_tokens: number;
  latency_ms: number;
  /** US dollars, for models of cloud providers */
  cost: number;
}

/** 0 and an empty list mean "no limit". */
export type Role = 'user' | 'viewer' | 'operator' | 'admin';

/** Whose key this page uses */
export interface Me {
  id: string;
  name: string;
  role: Role;
  /** Signed in with a company account, and not connected with a key */
  signed_in?: boolean;
  /** Whether this person can make personal API keys */
  personal_keys?: boolean;
}

/** The name of the login provider, or null if single sign-on is off */
export const getSignOnName = async (): Promise<string | null> =>
  (await api.get('/auth/methods')).data.single_sign_on?.name ?? null;

/** Signing in needs a page that SnapLLM itself serves: the session belongs to its address */
export const canSignIn = (): boolean =>
  typeof window !== 'undefined' && (apiTransportBaseUrl === '' || apiTransportBaseUrl === window.location.origin);

export const signIn = (): void => window.location.assign(`${apiV1()}/auth/login`);

export const signOut = async (): Promise<void> => {
  await api.post('/auth/logout', {});
  forgetContent();  // The next person at this browser should not see it
  window.location.assign('/');
};

export interface SignOnRule {
  /** Group or email address */
  match: string;
  role: Role;
  team: string | null;
}

export interface SignOnSettings extends KeyLimits {
  enabled: boolean;
  name: string;
  issuer: string;
  client_id: string;
  has_client_secret: boolean;
  public_url: string;
  scopes: string;
  groups_claim: string;
  allowed: string[];
  rules: SignOnRule[];
  role: Role;
  /** Id of the team of everybody without one from `rules` */
  team: string | null;
  session_hours: number;
  /** Personal API keys work so many days after the last sign-in. 0: there are none */
  personal_key_days?: number;
}

export interface SignOnReply {
  settings: SignOnSettings;
  configured: boolean;
  https_supported: boolean;
  key_required: boolean;
  /** Whether the login provider reports its accounts, so that people who leave lose access at once */
  scim?: { enabled: boolean; url: string; accounts: number; last_request: number | null };
}

export interface Person {
  id: string;
  name: string;
  email: string;
  role: Role;
  last_sign_in: number;
  blocked: boolean;
  /** Reported by the login provider */
  deactivated?: boolean;
  /** Whether the provider has reported an account of this person */
  reported?: boolean;
  /** Name of the team at the last sign-in */
  team: string | null;
  tokens_this_month: number;
  cost_this_month: number;
}

export const getSignOn = async (): Promise<SignOnReply> => (await api.get('/sign-on')).data;

/** Returns what is wrong with the provider, or null. The settings are saved in any case. */
export const saveSignOn = async (
  settings: Omit<SignOnSettings, 'has_client_secret'> & { client_secret?: string },
): Promise<string | null> => (await api.post('/sign-on', settings)).data.problem;

/** The token is only in this reply. The one before ends. */
export const startScim = async (): Promise<{ token: string; url: string }> => (await api.post('/sign-on/scim', {})).data;

export const stopScim = async (): Promise<void> => {
  await api.delete('/sign-on/scim');
};

export const listPeople = async (): Promise<Person[]> => (await api.get('/people')).data.people;

export const setPersonBlocked = async (id: string, blocked: boolean): Promise<void> => {
  await api.post(`/people/${encodeURIComponent(id)}`, { blocked });
};

export const getMe = async (): Promise<Me> => (await api.get('/me')).data;

export interface AuditEntry {
  time: string;
  action: string;
  target: string;
  actor: string;
  actor_name: string;
  address: string;
  request_id: string;
  status: number;
}

/** Empty fields do not limit the search */
export interface AuditSearch {
  text?: string;
  /** For example key.create, or key for all that begin with it */
  action?: string;
  result?: string;
  /** Time in UTC, as 2026-01-31T08:00:00Z */
  from?: string;
}

const auditParams = (search: AuditSearch) => Object.fromEntries(Object.entries(search).filter(([, value]) => value));

export const getAudit = async (limit: number, search: AuditSearch = {}, signal?: AbortSignal): Promise<AuditEntry[]> =>
  (await api.get('/audit', { params: { limit, ...auditParams(search) }, signal })).data.entries;

export const getAuditCsv = async (search: AuditSearch): Promise<Blob> =>
  (await api.get('/audit', { params: { format: 'csv', ...auditParams(search) }, responseType: 'blob' })).data;

export interface AuditProblem {
  kind: 'changed' | 'missing' | 'order' | 'restarted' | 'start' | 'unprotected';
  entries: number;
  after: string | null;
}

export interface AuditCheck {
  /** Null if the encryption key cannot be read */
  intact: boolean | null;
  logs: {
    log: 'changes' | 'tools';
    good: number;
    earlier: number;
    protected_since: string | null;
    last_number: number;
    last_time: string | null;
    problems: AuditProblem[];
    problem_count: number;
  }[];
}

export const checkAudit = async (): Promise<AuditCheck> => (await api.get('/audit/check')).data;

/** What a key or a person may use. 0 and an empty list mean no limit */
export interface KeyLimits {
  allowed_models: string[];
  requests_per_minute: number;
  tokens_per_day: number;
  tokens_per_month: number;
  /** Chats may go to cloud providers */
  allow_cloud: boolean;
  /** US dollars */
  cost_per_month: number;
  /** Whose tools may be used: names, or `*` for all */
  tool_servers: string[];
}

export interface ApiKeySettings extends KeyLimits {
  name: string;
  role: Role;
  /** Id of a team, whose limits count as well */
  team: string | null;
  /** Unix time, or null for no end */
  expires_at?: number | null;
  /** Where the key works, for example 10.0.0.0/8. Empty means everywhere */
  allowed_networks?: string[];
}

export interface TeamSettings extends KeyLimits {
  name: string;
}

/** API keys and people who share limits */
export interface Team extends TeamSettings {
  id: string;
  created_at: number;
  /** When false, the members cannot use models */
  enabled: boolean;
  keys: number;
  today: UsageAmount;
  this_month: UsageAmount;
}

/** What a key is, without its limits */
export interface KeyState {
  id: string;
  name: string;
  hint: string;
  created_at: number;
  enabled: boolean;
  expires_at?: number | null;
  expired?: boolean;
  allowed_networks?: string[];
  /** The key from before the last renewal, while it still works */
  old_key?: { hint: string; works_until: number } | null;
  last_used_at: number | null;
}

export interface NamedApiKey extends ApiKeySettings, KeyState {
  name: string;
  /** Id of the person if it is a personal key. Then its limits are those of the person */
  owner?: string | null;
  owner_name?: string;
  today: UsageAmount;
  this_month: UsageAmount;
}

export interface ApiKeyListResponse {
  keys: NamedApiKey[];
  /** False when programs on this computer can leave out their key */
  key_required: boolean;
  /** Null if a proxy hides it */
  your_address?: string | null;
  server_date: string;
}

export interface UsageRow extends UsageAmount {
  date: string;
  key_id: string;
  key_name: string;
  model: string;
  /** Of the key when it was used */
  team_id: string | null;
  team_name: string | null;
}

export interface UsageResponse {
  from: string;
  to: string;
  server_date: string;
  total: UsageAmount;
  rows: UsageRow[];
}

export const listApiKeys = async (): Promise<ApiKeyListResponse> => (await api.get('/keys')).data;

/** The secret is only in this reply; the server does not store it. */
export const createApiKey = async (
  settings: ApiKeySettings,
): Promise<{ api_key: string; key: NamedApiKey }> => (await api.post('/keys', settings)).data;

export const updateApiKey = async (
  id: string,
  changes: Partial<ApiKeySettings & { enabled: boolean; stop_old_key: boolean }>,
): Promise<{ key: NamedApiKey }> => (await api.post(`/keys/${encodeURIComponent(id)}`, changes)).data;

/** Gives a key a new secret. The present one works for some more seconds. */
export const renewApiKey = async (
  id: string,
  renewal: { keep_old_seconds: number; expires_at?: number | null },
): Promise<{ api_key: string; key: NamedApiKey }> => (await api.post(`/keys/${encodeURIComponent(id)}/renew`, renewal)).data;

export const deleteApiKey = async (id: string): Promise<void> => {
  await api.delete(`/keys/${encodeURIComponent(id)}`);
};

export interface OwnKeysResponse {
  keys: KeyState[];
  /** They stop so many days after the last sign-in. 0: there are none */
  days: number;
  /** Unix time at which they stop, unless the person signs in before */
  sign_in_before: number | null;
  your_address: string | null;
}

/** The personal keys of the person who is signed in */
export const listOwnKeys = async (): Promise<OwnKeysResponse> => (await api.get('/me/keys')).data;

export const createOwnKey = async (
  settings: Pick<ApiKeySettings, 'name' | 'expires_at' | 'allowed_networks'>,
): Promise<{ api_key: string; key: KeyState }> => (await api.post('/me/keys', settings)).data;

export const renewOwnKey = async (
  id: string,
  renewal: { keep_old_seconds: number; expires_at?: number | null },
): Promise<{ api_key: string; key: KeyState }> => (await api.post(`/me/keys/${encodeURIComponent(id)}/renew`, renewal)).data;

export const deleteOwnKey = async (id: string): Promise<void> => {
  await api.delete(`/me/keys/${encodeURIComponent(id)}`);
};

export type GuardrailRule = 'secrets' | 'cards' | 'ibans' | 'us_ssn' | 'emails' | 'words';
export type GuardrailAction = 'off' | 'mask' | 'block';
export type GuardrailReach = 'cloud' | 'servers' | 'all';

/** Only what is set is changed. */
export interface GuardrailSettings {
  applies_to?: GuardrailReach;
  rules?: Partial<Record<GuardrailRule, GuardrailAction>>;
  words?: string[];
}

export interface GuardrailState {
  applies_to: GuardrailReach;
  rules: Record<GuardrailRule, GuardrailAction>;
  words: string[];
  counts: Record<GuardrailRule, { masked: number; blocked: number }>;
  /** Why the rules could not be read. Nothing is sent to other servers then */
  problem?: string | null;
}

export interface GuardrailTest {
  found: Partial<Record<GuardrailRule, number>>;
  blocked: boolean;
  message: string | null;
  text: string | null;
}

export interface SavedReplies {
  enabled: boolean;
  replies: number;
  bytes: number;
  hits: number;
  misses: number;
  saved_tokens: number;
  saved_cost: number;
}

/** What repeated requests saved since the server started. */
export const getSavedReplies = async (): Promise<SavedReplies> => (await api.get('/saved-replies')).data;

export const clearSavedReplies = async (): Promise<void> => {
  await api.delete('/saved-replies');
};

export const getGuardrails = async (): Promise<GuardrailState> => (await api.get('/guardrails')).data;

export const saveGuardrails = async (settings: GuardrailSettings): Promise<void> => {
  await api.post('/guardrails', settings);
};

/** What a model would get of this text. */
export const testGuardrails = async (text: string): Promise<GuardrailTest> => (await api.post('/guardrails/test', { text })).data;

export type AlertTopic = 'limits' | 'servers' | 'errors' | 'security';
export type WebhookFormat = 'json' | 'slack' | 'discord' | 'microsoft_teams';

export interface Webhook {
  id: string;
  name: string;
  enabled: boolean;
  format: WebhookFormat;
  topics: AlertTopic[];
  /** Without the path, which can be a secret. Null if it cannot be decrypted */
  address: string | null;
  last_success: number | null;
  problem: string | null;
  waiting: number;
}

export interface WebhookSettings {
  name?: string;
  url?: string;
  enabled?: boolean;
  format?: WebhookFormat;
  topics?: AlertTopic[];
  new_signing_secret?: boolean;
}

export interface AlertState {
  warn_at_percent: number;
  webhooks: Webhook[];
  recent: Array<{ id: string; type: string; time: number; message: string }>;
  https_supported: boolean;
  /** Why the settings could not be read. No alerts are sent then */
  problem?: string | null;
}

export const getAlerts = async (): Promise<AlertState> => (await api.get('/alerts')).data;

export const setWarnAtPercent = async (percent: number): Promise<void> => {
  await api.post('/alerts', { warn_at_percent: percent });
};

/** Returns the signing secret if there is a new one. It cannot be read again. */
export const saveWebhook = async (id: string | null, settings: WebhookSettings): Promise<string | null> =>
  (await api.post(`/alerts/webhooks${id ? `/${encodeURIComponent(id)}` : ''}`, settings)).data.signing_secret ?? null;

/** Returns why the test did not arrive, or null. */
export const testWebhook = async (id: string): Promise<string | null> =>
  (await api.post(`/alerts/webhooks/${encodeURIComponent(id)}/test`, {}, { timeout: 40000 })).data.problem;

export const deleteWebhook = async (id: string): Promise<void> => {
  await api.delete(`/alerts/webhooks/${encodeURIComponent(id)}`);
};

export interface TraceSettings {
  enabled?: boolean;
  url?: string;
  /** How many of 100 requests are recorded */
  percent?: number;
  /** Replaces all of them */
  headers?: Record<string, string>;
}

export interface TraceState {
  enabled: boolean;
  url: string;
  percent: number;
  /** Names only */
  headers: string[];
  /** They cannot be decrypted, so they are needed again */
  headers_unreadable: boolean;
  sends_to: string | null;
  last_success: number | null;
  problem: string | null;
  waiting: number;
  sent: number;
  dropped: number;
  https_supported: boolean;
}

export const getTraces = async (): Promise<TraceState> => (await api.get('/traces')).data;

export const saveTraces = async (settings: TraceSettings): Promise<void> => {
  await api.post('/traces', settings);
};

/** Returns why the test did not arrive, or null. */
export const testTraces = async (): Promise<string | null> => (await api.post('/traces/test', {}, { timeout: 40000 })).data.problem;

export type AuditForwardingFormat = 'opentelemetry' | 'splunk' | 'elasticsearch' | 'json';

export interface AuditForwardingSettings {
  enabled?: boolean;
  format?: AuditForwardingFormat;
  url?: string;
  /** Replaces all of them */
  headers?: Record<string, string>;
}

export interface AuditForwardingState {
  enabled: boolean;
  format: AuditForwardingFormat;
  url: string;
  /** Names only */
  headers: string[];
  /** They cannot be decrypted, so they are needed again */
  headers_unreadable: boolean;
  sends_to: string | null;
  last_success: number | null;
  problem: string | null;
  waiting: number;
  sent: number;
  /** Refused, or gone from the log before they were sent */
  lost: number;
  https_supported: boolean;
}

export const getAuditForwarding = async (): Promise<AuditForwardingState> => (await api.get('/audit/forwarding')).data;

export const saveAuditForwarding = async (settings: AuditForwardingSettings): Promise<void> => {
  await api.post('/audit/forwarding', settings);
};

/** Returns why the test did not arrive, or null. */
export const testAuditForwarding = async (): Promise<string | null> =>
  (await api.post('/audit/forwarding/test', {}, { timeout: 40000 })).data.problem;

export const listTeams = async (): Promise<Team[]> => (await api.get('/teams')).data.teams;

export const createTeam = async (settings: TeamSettings): Promise<Team> => (await api.post('/teams', settings)).data.team;

export const updateTeam = async (id: string, changes: Partial<TeamSettings & { enabled: boolean }>): Promise<Team> =>
  (await api.post(`/teams/${encodeURIComponent(id)}`, changes)).data.team;

export const deleteTeam = async (id: string): Promise<void> => {
  await api.delete(`/teams/${encodeURIComponent(id)}`);
};

export const getUsage = async (days: number): Promise<UsageResponse> =>
  (await api.get('/usage', { params: { days } })).data;

export const getUsageCsv = async (days: number, keyId?: string, teamId?: string): Promise<Blob> =>
  (await api.get('/usage', {
    params: { days, format: 'csv', ...(keyId ? { key_id: keyId } : {}), ...(teamId ? { team_id: teamId } : {}) },
    responseType: 'blob',
  })).data;

// ============================================================================
// Model Routes
// ============================================================================

/** order: the first that works; overflow: skip full servers; share: spread the chats; split: by percent */
export type RouteMode = 'order' | 'overflow' | 'share' | 'cheapest' | 'fastest' | 'split';

export interface ModelRouteSettings {
  /** May end in "*" to match any ending */
  name: string;
  /** Best first */
  models: string[];
  mode: RouteMode;
  /** With split: percent of the new conversations for each model, together 100 */
  shares?: number[];
}

export interface ModelRoute {
  name: string;
  models: Array<{
    name: string;
    loaded: boolean;
    /** US dollars for a usual chat; 0 for models of your own, null if not known */
    usual_cost?: number | null;
    /** For a reply of 200 tokens, null until it was measured */
    usual_seconds?: number | null;
    /** Percent of the new conversations, null if the mode is not split */
    share?: number | null;
  }>;
  mode: RouteMode;
  /** The model that would answer a new chat now */
  active_model: string | null;
}

export const listRoutes = async (): Promise<ModelRoute[]> => (await api.get('/routes')).data.routes;

/** Creates a route, or changes the one called `previousName`. */
export const saveRoute = async (settings: ModelRouteSettings, previousName?: string): Promise<void> => {
  await api.post('/routes', { ...settings, ...(previousName ? { previous_name: previousName } : {}) });
};

export const deleteRoute = async (name: string): Promise<void> => {
  await api.delete(`/routes/${encodeURIComponent(name)}`);
};

// ============================================================================
// Documents
// ============================================================================

export interface StoredDocument {
  id: string;
  name: string;
  created_at: number;
  bytes: number;
  passages: number;
}

export interface DocumentCollection {
  id: string;
  name: string;
  embedding_model: string;
  /** Everybody who may use models can search it */
  shared: boolean;
  created_at: number;
  /** Empty if it is yours */
  owner_name: string;
  can_change: boolean;
  document_count: number;
  passage_count: number;
  bytes: number;
  /** Only when one collection is requested */
  documents?: StoredDocument[];
}

/** A part of a document that fits a question */
export interface FoundPassage {
  number: number;
  document_id: string;
  document: string;
  page: number | null;
  text: string;
  similarity: number;
}

const collectionPath = (id: string) => `/collections/${encodeURIComponent(id)}`;

/** `unreadable` is only there for admins, and if there are such collections. */
export const listCollections = async (): Promise<{ collections: DocumentCollection[]; unreadable?: number }> =>
  (await api.get('/collections')).data;

export const getCollection = async (id: string): Promise<DocumentCollection> => (await api.get(collectionPath(id))).data.collection;

export const createCollection = async (
  settings: { name: string; embedding_model: string; shared: boolean },
): Promise<DocumentCollection> => (await api.post('/collections', settings)).data.collection;

export const updateCollection = async (id: string, changes: { name?: string; shared?: boolean }): Promise<void> => {
  await api.post(collectionPath(id), changes);
};

export const deleteCollection = async (id: string): Promise<void> => {
  await api.delete(collectionPath(id));
};

/** Replaces a document with the same name. A long one can take minutes. */
export const addDocument = async (id: string, name: string, text: string): Promise<StoredDocument> =>
  (await api.post(`${collectionPath(id)}/documents`, { name, text }, { timeout: 0 })).data.document;

export const deleteDocument = async (id: string, document: string): Promise<void> => {
  await api.delete(`${collectionPath(id)}/documents/${encodeURIComponent(document)}`);
};

export const searchDocuments = async (id: string, question: string): Promise<FoundPassage[]> =>
  (await api.post(`${collectionPath(id)}/search`, { question })).data.passages;

// ============================================================================
// Other Servers
// ============================================================================

/** Prices are US dollars per million tokens */
export interface CloudModel {
  name: string;
  input_price: number;
  cached_price: number;
  output_price: number;
}

export interface RemoteServerSettings {
  name: string;
  url: string;
  enabled: boolean;
  /** Chats it can answer at the same time */
  parallel: number;
  /** Left out to keep the saved key; empty to remove it */
  api_key?: string;
  /** On the internet: only `cloud_models` can be used */
  cloud?: boolean;
  cloud_models?: CloudModel[];
  /** US dollars, 0 for no limit */
  monthly_budget?: number;
}

export interface RemoteServer {
  name: string;
  url: string;
  enabled: boolean;
  has_api_key: boolean;
  state: 'online' | 'offline' | 'checking' | 'off';
  /** Why it is offline */
  error: string | null;
  /** As the server names them; here they are called "<server>/<model>" */
  models: string[];
  latency_ms: number;
  parallel: number;
  active_chats: number;
  /** Routes prefer other servers for this long */
  paused_seconds: number;
  pause_reason: string | null;
  cloud?: boolean;
  cloud_models?: CloudModel[];
  /** All models of the provider; prices are 0 if it does not report them */
  offered_models?: CloudModel[];
  monthly_budget?: number;
  spent_this_month?: number;
}

export const listServers = async (): Promise<{ servers: RemoteServer[]; https_supported: boolean }> =>
  (await api.get('/servers')).data;

/** Connects a server, or changes the one called `previousName`. */
export const saveServer = async (settings: RemoteServerSettings, previousName?: string): Promise<RemoteServer> =>
  (await api.post('/servers', { ...settings, ...(previousName ? { previous_name: previousName } : {}) })).data.server;

export const checkServer = async (name: string): Promise<RemoteServer> =>
  (await api.post(`/servers/${encodeURIComponent(name)}/check`)).data.server;

export const deleteServer = async (name: string): Promise<void> => {
  await api.delete(`/servers/${encodeURIComponent(name)}`);
};

// ============================================================================
// Tools of Other Servers (MCP)
// ============================================================================

export interface Tool {
  /** For models: `<server>__<tool>` */
  name: string;
  server: string;
  description: string;
  parameters: Record<string, unknown>;
}

export interface ToolResult {
  content: Array<{ type: string; text?: string; uri?: string; resource?: { text?: string } }>;
  is_error: boolean;
  structured_content?: unknown;
}

export interface OfferedTool {
  name: string;
  shown_name: string | null;
  description: string;
  parameters: Record<string, unknown> | null;
  state: 'new' | 'allowed' | 'changed' | 'missing' | 'unusable';
  /** Why it cannot be used */
  problem: string | null;
  fingerprint: string;
  /** If it has changed since */
  allowed_before: { description: string; parameters: Record<string, unknown> } | null;
}

export interface ToolServerSettings {
  name: string;
  url: string;
  enabled: boolean;
  internet: boolean;
  /** Left out to keep the saved key; empty to remove it */
  api_key?: string;
}

export interface ToolServer {
  name: string;
  url: string;
  enabled: boolean;
  internet: boolean;
  has_api_key: boolean;
  state: 'off' | 'unknown' | 'online' | 'offline';
  error: string | null;
  tools: OfferedTool[];
}

// ============================================================================
// Batches: many requests in a file, answered in the background
// ============================================================================

export interface BatchJob {
  id: string;
  endpoint: string;
  status: 'failed' | 'in_progress' | 'finalizing' | 'completed' | 'expired' | 'cancelling' | 'cancelled';
  input_file_id: string;
  output_file_id: string | null;
  error_file_id: string | null;
  created_at: number;
  expires_at: number;
  request_counts: { total: number; completed: number; failed: number };
  metadata: Record<string, string> | null;
  errors: { data: Array<{ message: string; line: number | null }> } | null;
  /** Why it does not go on now */
  waiting_for: string | null;
  owner?: { id: string; name: string; is_me: boolean };
}

const atRoot = () => ({ baseURL: apiTransportBaseUrl });

export const startBatch = async (requests: Blob, name: string, endpoint: string, window: string): Promise<BatchJob> => {
  const form = new FormData();
  form.append('purpose', 'batch');
  form.append('file', requests, name);
  const file: { id: string } = await (await postRaw('/v1/files', form, {})).json();
  return (await api.post('/v1/batches', {
    input_file_id: file.id, endpoint, completion_window: window, metadata: { name: name.slice(0, 100) },
  }, atRoot())).data;
};

export const listBatches = async (all: boolean): Promise<BatchJob[]> =>
  (await api.get('/v1/batches', { ...atRoot(), params: { limit: 100, ...(all ? { all: true } : {}) } })).data.data;

export const cancelBatch = async (id: string): Promise<BatchJob> =>
  (await api.post(`/v1/batches/${encodeURIComponent(id)}/cancel`, {}, atRoot())).data;

/** Also deletes its files */
export const deleteBatch = async (id: string): Promise<void> => {
  await api.delete(`/v1/batches/${encodeURIComponent(id)}`, atRoot());
};

export const getFileText = async (id: string): Promise<string> =>
  (await api.get<Blob>(`/v1/files/${encodeURIComponent(id)}/content`, { ...atRoot(), responseType: 'blob' })).data.text();

/** Tools that may be used with the current key */
export const listTools = async (): Promise<Tool[]> => (await api.get('/tools')).data.tools;

export const callTool = async (name: string, input: Record<string, unknown>): Promise<ToolResult> =>
  (await api.post('/tools/call', { name, arguments: input }, { timeout: 120000 })).data;

export const listToolServers = async (): Promise<{ tool_servers: ToolServer[]; https_supported: boolean }> =>
  (await api.get('/tool-servers')).data;

export const saveToolServer = async (settings: ToolServerSettings, previousName?: string): Promise<ToolServer> =>
  (await api.post('/tool-servers', { ...settings, ...(previousName ? { previous_name: previousName } : {}) }, { timeout: 120000 })).data.tool_server;

export const checkToolServer = async (name: string): Promise<ToolServer> =>
  (await api.post(`/tool-servers/${encodeURIComponent(name)}/check`, {}, { timeout: 120000 })).data.tool_server;

/** The fingerprints make sure that only what was shown is allowed. */
export const chooseTools = async (server: string, allow: OfferedTool[], forbid: string[]): Promise<ToolServer> =>
  (await api.post(`/tool-servers/${encodeURIComponent(server)}/tools`, {
    allow: Object.fromEntries(allow.map(({ name, fingerprint }) => [name, fingerprint])), forbid,
  })).data.tool_server;

export const deleteToolServer = async (name: string): Promise<void> => {
  await api.delete(`/tool-servers/${encodeURIComponent(name)}`);
};

// ============================================================================
// Backup
// ============================================================================

export type BackupPart = 'settings' | 'keys' | 'sign_on' | 'routes' | 'servers' | 'usage' | 'document_keys' | 'alerts' | 'guardrails' | 'traces' | 'audit_forwarding' | 'tool_servers';

export interface BackupContent {
  created_at: number;
  snapllm_version: string;
  /** `count` is null for the settings */
  parts: Array<{ name: BackupPart; count: number | null }>;
}

export const createBackup = async (passphrase: string): Promise<Blob> => {
  const { data } = await api.post<string>('/backup', { passphrase }, { transformResponse: (text: string) => {
    // Errors stay readable; the backup itself must not be changed
    try {
      const reply = JSON.parse(text);
      return reply.error ? reply : text;
    } catch {
      return text;
    }
  } });
  return new Blob([data], { type: 'application/octet-stream' });
};

export const checkBackup = async (backup: string, passphrase: string): Promise<BackupContent> =>
  (await api.post('/backup/check', { backup, passphrase })).data;

/** Prepares the restore. It is carried out when the server starts again. */
export const restoreBackup = async (backup: string, passphrase: string, parts: BackupPart[]): Promise<void> => {
  await api.post('/backup/restore', { backup, passphrase, parts });
};
