import { useState, useMemo } from 'react';
import { Copy, CheckCircle, Server } from 'lucide-react';
import { getApiBaseUrl } from '../lib/api';

interface EndpointExample {
  method: string;
  path: string;
  description: string;
  requestBody?: string;
  responseBody?: string;
  curlExample: string;
}

export default function ApiDocs() {
  const serverUrl = useMemo(() => getApiBaseUrl(), []);
  const [copiedId, setCopiedId] = useState<string | null>(null);

  const copyToClipboard = (text: string, id: string) => {
    navigator.clipboard.writeText(text);
    setCopiedId(id);
    setTimeout(() => setCopiedId(null), 2000);
  };

  const endpoints: EndpointExample[] = [
    {
      method: 'GET',
      path: '/health',
      description: 'Check server health status',
      responseBody: JSON.stringify({ status: 'ok' }, null, 2),
      curlExample: `curl ${serverUrl}/health`,
    },
    {
      method: 'GET',
      path: '/v1/models',
      description: 'List all loaded models',
      responseBody: JSON.stringify({
        object: 'list',
        data: [
          {
            id: 'gpt-oss-20b',
            object: 'model',
            created: 1234567890,
            owned_by: 'snapllm',
          },
        ],
      }, null, 2),
      curlExample: `curl ${serverUrl}/v1/models`,
    },
    {
      method: 'POST',
      path: '/api/v1/models/load',
      description: 'Load a model into memory',
      requestBody: JSON.stringify({
        model_id: 'my-model',
        file_path: 'D:\\Models\\model.gguf',
        strategy: 'auto',
      }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        message: 'Model loaded: my-model',
        model: 'my-model',
        load_time_ms: 1500,
        cache_only: false,
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/models/load \\
  -H "Content-Type: application/json" \\
  -d '{
    "model_id": "my-model",
    "file_path": "D:\\\\Models\\\\model.gguf",
    "strategy": "auto"
  }'`,
    },
    {
      method: 'POST',
      path: '/api/v1/models/switch',
      description: 'Switch to an already loaded model',
      requestBody: JSON.stringify({
        name: 'my-model',
      }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        message: 'Switched to model: my-model',
        model: 'my-model',
        switch_time_ms: 0.42,
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/models/switch \\
  -H "Content-Type: application/json" \\
  -d '{"name": "my-model"}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/models/unload',
      description: 'Unload a model from memory',
      requestBody: JSON.stringify({
        name: 'my-model',
      }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        message: 'Model unloaded: my-model',
        current_model: null,
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/models/unload \\
  -H "Content-Type: application/json" \\
  -d '{"name": "my-model"}'`,
    },
    {
      method: 'POST',
      path: '/v1/chat/completions',
      description: 'Generate chat completion (OpenAI-compatible). Supports tool calling with tools, tool_choice and parallel_tool_calls. response_format makes sure that the answer is JSON, or matches a JSON schema. stop ends the answer before a given text. For models that can see, content can be a list with pictures: {"type": "image_url", "image_url": {"url": "data:image/png;base64,..."}}.',
      requestBody: JSON.stringify({
        model: 'gpt-oss-20b',
        messages: [
          { role: 'user', content: 'What is the capital of France?' },
        ],
        max_tokens: 512,
        stream: false,
      }, null, 2),
      responseBody: JSON.stringify({
        id: 'chatcmpl-123',
        object: 'chat.completion',
        created: 1234567890,
        model: 'gpt-oss-20b',
        choices: [
          {
            index: 0,
            message: {
              role: 'assistant',
              content: 'The capital of France is Paris.',
            },
            finish_reason: 'stop',
          },
        ],
        usage: {
          prompt_tokens: 10,
          completion_tokens: 8,
          total_tokens: 18,
          tokens_per_second: 15.23,
        },
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/chat/completions \\
  -H "Content-Type: application/json" \\
  -d '{
    "model": "gpt-oss-20b",
    "messages": [
      {"role": "user", "content": "What is the capital of France?"}
    ],
    "max_tokens": 512,
    "stream": false
  }'`,
    },
    {
      method: 'POST',
      path: '/v1/chat/completions',
      description: 'Streaming chat completion (set stream: true)',
      requestBody: JSON.stringify({
        model: 'gpt-oss-20b',
        messages: [
          { role: 'user', content: 'Tell me a story' },
        ],
        stream: true,
      }, null, 2),
      responseBody: `data: {"id":"chatcmpl-123","choices":[{"delta":{"content":"Once"}}]}

data: {"id":"chatcmpl-123","choices":[{"delta":{"content":" upon"}}]}

data: {"id":"chatcmpl-123","choices":[{"delta":{"content":" a"}}]}

data: [DONE]`,
      curlExample: `curl -X POST ${serverUrl}/v1/chat/completions \\
  -H "Content-Type: application/json" \\
  -d '{
    "model": "gpt-oss-20b",
    "messages": [{"role": "user", "content": "Tell me a story"}],
    "stream": true
  }'`,
    },
    {
      method: 'POST',
      path: '/v1/completions',
      description: 'Go on with a text, for code editors. With suffix, a code model such as Qwen2.5-Coder writes what belongs between prompt and suffix.',
      requestBody: JSON.stringify({ model: 'coder', prompt: 'def add(a, b):\n    return ', suffix: '\n\nprint(add(1, 2))', max_tokens: 32 }, null, 2),
      responseBody: JSON.stringify({ id: 'cmpl-123', object: 'text_completion', model: 'coder', choices: [{ index: 0, text: 'a + b', logprobs: null, finish_reason: 'stop' }] }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/completions \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"model": "coder", "prompt": "def add(a, b):", "max_tokens": 32}'`,
    },
    {
      method: 'POST',
      path: '/v1/images/generations',
      description: 'Create pictures with an image model on this computer, from apps made for OpenAI. Also takes n, quality, output_format (png or jpeg), response_format (b64_json or url), negative_prompt, steps and seed.',
      requestBody: JSON.stringify({ model: 'sd15', prompt: 'A lighthouse at dawn', size: '512x512' }, null, 2),
      responseBody: JSON.stringify({ created: 1798500000, data: [{ b64_json: '...' }], model: 'sd15', output_format: 'png', size: '512x512', seed: 1234 }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/images/generations \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"model": "sd15", "prompt": "A lighthouse at dawn", "size": "512x512"}'`,
    },
    {
      method: 'POST',
      path: '/v1/audio/transcriptions',
      description: 'Turn speech into text, for apps made for OpenAI. Send a form with the file (WAV, MP3 or FLAC, up to 60 minutes) and a model that listens, such as Qwen3-ASR. Also takes language, prompt (names that occur), response_format (json, text, srt, vtt or verbose_json), temperature and stream.',
      requestBody: 'multipart/form-data with: file, model',
      responseBody: JSON.stringify({ text: 'The meeting starts at half past nine.', usage: { type: 'tokens', input_tokens: 99, output_tokens: 10, total_tokens: 109 } }, null, 2),
      curlExample: `curl ${serverUrl}/v1/audio/transcriptions \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -F file=@meeting.mp3 -F model=qwen3-asr -F response_format=srt`,
    },
    {
      method: 'POST',
      path: '/v1/audio/speech',
      description: 'Turn text into speech, for apps made for OpenAI. The model must be able to speak, such as Soprano (English) or Qwen3-TTS (ten languages). Models on this computer make wav or pcm and have one voice. Also takes language, such as "de".',
      requestBody: JSON.stringify({ model: 'soprano', input: 'The train leaves at seven.', response_format: 'wav' }, null, 2),
      responseBody: 'The sound (audio/wav)',
      curlExample: `curl ${serverUrl}/v1/audio/speech \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"model": "soprano", "input": "The train leaves at seven.", "response_format": "wav"}' -o speech.wav`,
    },
    {
      method: 'POST',
      path: '/v1/responses',
      description: 'Generate an answer in the newer format of OpenAI. Supports streaming, function tools, and text.format for JSON. SnapLLM does not store chats, so send the whole conversation in input; previous_response_id is refused.',
      requestBody: JSON.stringify({
        model: 'gpt-oss-20b',
        instructions: 'Answer in one sentence.',
        input: 'What is the capital of France?',
      }, null, 2),
      responseBody: JSON.stringify({
        id: 'resp_123',
        object: 'response',
        status: 'completed',
        model: 'gpt-oss-20b',
        output: [{
          id: 'msg_123',
          type: 'message',
          role: 'assistant',
          status: 'completed',
          content: [{ type: 'output_text', text: 'The capital of France is Paris.', annotations: [] }],
        }],
        usage: { input_tokens: 24, output_tokens: 8, total_tokens: 32 },
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/responses \\
  -H "Content-Type: application/json" \\
  -d '{
    "model": "gpt-oss-20b",
    "instructions": "Answer in one sentence.",
    "input": "What is the capital of France?"
  }'`,
    },
    {
      method: 'POST',
      path: '/v1/embeddings',
      description: 'Turn texts into vectors (OpenAI-compatible), so that a program can search documents by meaning. The model must be made for this, such as nomic-embed-text or Qwen3-Embedding. input is one text or up to 2048. encoding_format base64 is smaller and faster.',
      requestBody: JSON.stringify({
        model: 'nomic-embed-text',
        input: ['search_document: Paris is the capital of France.'],
      }, null, 2),
      responseBody: JSON.stringify({
        object: 'list',
        data: [{ object: 'embedding', index: 0, embedding: [0.0123, -0.0456, 0.0789] }],
        model: 'nomic-embed-text',
        usage: { prompt_tokens: 13, total_tokens: 13 },
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/embeddings \\
  -H "Content-Type: application/json" \\
  -d '{
    "model": "nomic-embed-text",
    "input": ["search_document: Paris is the capital of France."]
  }'`,
    },
    {
      method: 'POST',
      path: '/v1/rerank',
      description: 'Sort texts by how well they answer a question (compatible with Cohere, Jina and vLLM). The model must be made for this, such as bge-reranker-v2-m3 or Qwen3-Reranker. index is the place of the text in the request, from 0. Clients of Cohere can use /v2/rerank.',
      requestBody: JSON.stringify({
        model: 'bge-reranker-v2-m3',
        query: 'What is the capital of France?',
        documents: ['Lyon is a city in France.', 'Paris is the capital of France.'],
        top_n: 1,
      }, null, 2),
      responseBody: JSON.stringify({
        object: 'list',
        model: 'bge-reranker-v2-m3',
        results: [{ index: 1, relevance_score: 0.9998 }],
        usage: { prompt_tokens: 34, total_tokens: 34 },
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/rerank \\
  -H "Content-Type: application/json" \\
  -d '{
    "model": "bge-reranker-v2-m3",
    "query": "What is the capital of France?",
    "documents": ["Lyon is a city in France.", "Paris is the capital of France."],
    "top_n": 1
  }'`,
    },
    {
      method: 'POST',
      path: '/api/v1/collections/{id}/search',
      description: 'Find the passages of a document collection that fit a question. Collections are made on the Documents page or with POST /api/v1/collections. To get an answer from a model instead, add "collection": "<id>" to /v1/chat/completions; the reply then has the passages as sources.',
      requestBody: JSON.stringify({ question: 'When does the contract with Miller end?', limit: 5 }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        passages: [{
          number: 1, document_id: 'doc_0123456789abcdef', document: 'miller.pdf', page: 2,
          text: 'The contract with Miller ends in May.', similarity: 0.82,
        }],
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/collections/col_0123456789abcdef/search \\
  -H "Content-Type: application/json" \\
  -d '{"question": "When does the contract with Miller end?"}'`,
    },
    {
      method: 'GET',
      path: '/api/v1/models/cache/stats',
      description: 'Get vPID cache statistics',
      responseBody: JSON.stringify({
        status: 'success',
        models: [
          {
            model_id: 'my-model',
            processing_hits: 150,
            processing_misses: 20,
            processing_hit_rate: 0.88,
            memory_usage_mb: 512,
          },
        ],
        total_memory_mb: 512,
      }, null, 2),
      curlExample: `curl ${serverUrl}/api/v1/models/cache/stats`,
    },
    {
      method: 'POST',
      path: '/api/v1/generate',
      description: 'Generate text from a prompt (non-chat)',
      requestBody: JSON.stringify({
        prompt: 'Write a haiku about AI',
        max_tokens: 256,
        temperature: 0.7,
      }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        prompt: 'Write a haiku about AI',
        generated_text: 'Silicon dreams flow\nNeural pathways light the dark\nIntelligence blooms',
        model: 'my-model',
        generation_time_s: 0.85,
        tokens_per_second: 45.2,
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/generate \\
  -H "Content-Type: application/json" \\
  -d '{
    "prompt": "Write a haiku about AI",
    "max_tokens": 256,
    "temperature": 0.7
  }'`,
    },
    {
      method: 'POST',
      path: '/api/v1/keys',
      description: 'Create a named API key (admin key needed). The key is shown only in this reply. The role is user, viewer, operator or admin. Limits are optional; 0 means no limit. allow_cloud lets the key use cloud providers, and cost_per_month is its budget for them in US dollars. team is the id of a team whose limits count as well. expires_at is the Unix time at which the key ends, and allowed_networks lists the addresses from which it works. POST /api/v1/keys/{id}/renew gives the key a new secret, and keep_old_seconds lets the old one work for some more time. People who have signed in use /api/v1/me/keys in the same way for their personal keys, without a role or limits.',
      requestBody: JSON.stringify({
        name: 'Website chatbot',
        allowed_models: ['my-model'],
        requests_per_minute: 30,
        tokens_per_day: 100000,
        tokens_per_month: 0,
      }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        api_key: 'snapllm_...',
        key: { id: 'key_1a2b3c4d5e6f7a8b', name: 'Website chatbot', enabled: true },
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/keys \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"name": "Website chatbot", "tokens_per_day": 100000}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/teams',
      description: 'Create a team (admin key needed). API keys and people in it share its limits; those of each key count as well. GET lists the teams with their use; POST /api/v1/teams/{id} changes one, and enabled: false pauses it; DELETE /api/v1/teams/{id} removes one without members.',
      requestBody: JSON.stringify({ name: 'Support', tokens_per_month: 1000000, allow_cloud: true, cost_per_month: 50 }, null, 2),
      responseBody: JSON.stringify({ status: 'success', team: { id: 'team_1a2b3c4d5e6f7a8b', name: 'Support', enabled: true, keys: 0 } }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/teams \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"name": "Support", "tokens_per_month": 1000000}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/routes',
      description: 'Create or change a route (admin key needed): a name that apps can use in place of a model. The mode decides who answers: order (the first that works), overflow (skip full servers) or share (spread the chats). A name ending in * matches every name that starts this way. GET lists the routes; DELETE /api/v1/routes/{name} removes one.',
      requestBody: JSON.stringify({ name: 'fast', models: ['small-model', 'big-model'], mode: 'order' }, null, 2),
      responseBody: JSON.stringify({ status: 'success', name: 'fast' }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/routes \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"name": "fast", "models": ["small-model", "big-model"]}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/servers',
      description: 'Connect or change a server that runs models, such as vLLM, SGLang, Ollama or another SnapLLM (admin key needed). Its models can then be used as server/model in chats and routes. GET lists the servers; POST /api/v1/servers/{name}/check asks one for its models now; DELETE /api/v1/servers/{name} removes one. API keys are never returned. For a cloud provider, add cloud: true, cloud_models (name, input_price, cached_price and output_price in US dollars per million tokens) and monthly_budget; cloud providers must be allowed in Settings.',
      requestBody: JSON.stringify({ name: 'gpu-box', url: 'http://192.168.1.20:8000', api_key: 'key-of-that-server' }, null, 2),
      responseBody: JSON.stringify({
        status: 'success',
        server: {
          name: 'gpu-box', url: 'http://192.168.1.20:8000', enabled: true, has_api_key: true,
          state: 'online', error: null, models: ['my-model'], latency_ms: 4.2, checked_at: 1767225600,
        },
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/servers \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"name": "gpu-box", "url": "http://192.168.1.20:8000"}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/backup',
      description: 'Encrypted backup of settings, API keys, single sign-on, routes, servers and usage (admin key needed). The reply is the backup file. The passphrase must have at least 12 characters. POST /api/v1/backup/check shows what is in a backup; POST /api/v1/backup/restore restores it at the next start of the server. Both take backup (the text of the file) and passphrase; restore also takes parts.',
      requestBody: JSON.stringify({ passphrase: 'several random words' }, null, 2),
      responseBody: JSON.stringify({
        format: 'snapllm-backup', version: 1,
        key: { algorithm: 'argon2id', memory_kib: 65536, passes: 3, salt: '...' }, data: '...',
      }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/backup \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"passphrase": "several random words"}' -o snapllm.snapbackup`,
    },
    {
      method: 'GET',
      path: '/api/v1/usage',
      description: 'Requests and tokens per day, key and model. Choose the period with days, or from and to; add format=csv for a spreadsheet. A named key sees only its own usage.',
      responseBody: JSON.stringify({
        status: 'success',
        from: '2026-01-01',
        to: '2026-01-30',
        total: { requests: 12, input_tokens: 5400, cached_tokens: 3100, output_tokens: 1900, total_tokens: 7300 },
        rows: [{
          date: '2026-01-30', key_id: 'admin', key_name: 'Admin', model: 'my-model',
          requests: 12, input_tokens: 5400, cached_tokens: 3100, output_tokens: 1900,
        }],
      }, null, 2),
      curlExample: `curl "${serverUrl}/api/v1/usage?days=30" \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY"`,
    },
    {
      method: 'GET',
      path: '/api/v1/people',
      description: 'People who have signed in with their company account. Needs an admin. Block one with POST /api/v1/people/{id} and {"blocked": true}.',
      responseBody: JSON.stringify({
        status: 'success',
        people: [{
          id: 'person_4c1f…', name: 'Ana', email: 'ana@example.com', role: 'user', last_sign_in: 1769764364,
          blocked: false, tokens_this_month: 5400, cost_this_month: 0,
        }],
      }, null, 2),
      curlExample: `curl ${serverUrl}/api/v1/people \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY"`,
    },
    {
      method: 'GET',
      path: '/api/v1/metrics',
      description: 'Counters in the text format of Prometheus: requests, tokens, response times, waiting requests, connected servers and costs (role viewer or higher).',
      responseBody: 'snapllm_model_output_tokens_total{model="my-model"} 5120\nsnapllm_inferences_waiting 0',
      curlExample: `curl ${serverUrl}/api/v1/metrics \\
  -H "Authorization: Bearer $VIEWER_KEY"`,
    },
    {
      method: 'GET',
      path: '/api/v1/saved-replies',
      description: 'What saved answers did since the server started (role viewer or higher). Switch them on in Settings. A request with the header Cache-Control: no-cache gets a new answer. DELETE deletes all saved answers (admin key needed).',
      responseBody: JSON.stringify({ status: 'success', enabled: true, replies: 12, bytes: 20480, hits: 340, misses: 60, saved_tokens: 91200, saved_cost: 0.18 }, null, 2),
      curlExample: `curl ${serverUrl}/api/v1/saved-replies \\
  -H "Authorization: Bearer $VIEWER_KEY"`,
    },
    {
      method: 'POST',
      path: '/v1/files',
      description: 'Upload a file for a batch, with one request on each line. GET lists your files, and GET /v1/files/{id}/content downloads one.',
      responseBody: JSON.stringify({ id: 'file-0123456789abcdef01234567', object: 'file', bytes: 2048, created_at: 1790000000, expires_at: 1792592000, filename: 'questions.jsonl', purpose: 'batch', status: 'processed' }, null, 2),
      curlExample: `curl ${serverUrl}/v1/files \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -F purpose=batch -F file=@questions.jsonl`,
    },
    {
      method: 'POST',
      path: '/v1/batches',
      description: 'Answer all requests of a file in the background. GET /v1/batches/{id} shows how far it is, waiting_for says why it does not go on, and POST /v1/batches/{id}/cancel stops it.',
      requestBody: JSON.stringify({ input_file_id: 'file-0123456789abcdef01234567', endpoint: '/v1/chat/completions', completion_window: '24h' }, null, 2),
      responseBody: JSON.stringify({ id: 'batch_0123456789abcdef01234567', object: 'batch', status: 'in_progress', request_counts: { total: 1000, completed: 0, failed: 0 }, waiting_for: null }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/v1/batches \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"input_file_id": "file-0123456789abcdef01234567", "endpoint": "/v1/chat/completions", "completion_window": "24h"}'`,
    },
    {
      method: 'POST',
      path: '/mcp',
      description: 'Tools of connected servers, for programs that speak the Model Context Protocol. The API key needs tool_servers in its limits.',
      requestBody: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'tools/list' }, null, 2),
      responseBody: JSON.stringify({ jsonrpc: '2.0', id: 1, result: { tools: [{ name: 'files__read', description: 'Reads a file', inputSchema: { type: 'object' } }] } }, null, 2),
      curlExample: `claude mcp add --transport http snapllm ${serverUrl}/mcp \\
  --header "Authorization: Bearer $SNAPLLM_API_KEY"`,
    },
    {
      method: 'POST',
      path: '/api/v1/tools/call',
      description: 'Use a tool. GET /api/v1/tools lists those that the key may use. is_error is true if the tool did not work.',
      requestBody: JSON.stringify({ name: 'files__read', arguments: { path: 'list.txt' } }, null, 2),
      responseBody: JSON.stringify({ status: 'success', content: [{ type: 'text', text: 'Milk and eggs' }], is_error: false }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/tools/call \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"name": "files__read", "arguments": {"path": "list.txt"}}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/guardrails',
      description: 'Choose what happens to secrets and personal data in requests (admin key needed). Each rule is off, mask or block. applies_to is cloud, servers or all. GET shows the rules and how often they were used; POST /api/v1/guardrails/test shows what a model would get of a text.',
      requestBody: JSON.stringify({ applies_to: 'cloud', rules: { secrets: 'mask', cards: 'block' }, words: ['Project Falcon'] }, null, 2),
      responseBody: JSON.stringify({ status: 'success', applies_to: 'cloud', rules: { secrets: 'mask', cards: 'block', ibans: 'off', us_ssn: 'off', emails: 'off', words: 'off' }, words: ['Project Falcon'] }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/guardrails \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"rules": {"secrets": "mask", "cards": "block"}}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/alerts/webhooks',
      description: 'Add a webhook that gets alerts (admin key needed). format is json, slack, discord or microsoft_teams; topics are limits, servers, errors and security. Messages in json are signed with signing_secret, which is shown only in this reply. GET /api/v1/alerts lists webhooks and recent alerts; POST /api/v1/alerts/webhooks/{id}/test sends a test.',
      requestBody: JSON.stringify({ name: 'Ops', url: 'https://hooks.example.com/abc', format: 'json', topics: ['limits', 'servers'] }, null, 2),
      responseBody: JSON.stringify({ status: 'success', webhook: { id: 'webhook_1a2b3c4d5e6f7a8b', name: 'Ops', enabled: true, address: 'https://hooks.example.com:443' }, signing_secret: 'whsec_...' }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/alerts/webhooks \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"name": "Ops", "url": "https://hooks.example.com/abc", "format": "slack"}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/traces',
      description: 'Send traces to a monitoring tool that reads OpenTelemetry over HTTP with JSON (admin key needed). They tell how long each request took and which models were tried, without prompts, replies and keys. percent is how many of 100 requests are recorded. GET shows the settings and whether the last ones arrived; POST /api/v1/traces/test sends a test.',
      requestBody: JSON.stringify({ enabled: true, url: 'http://localhost:4318', percent: 100, headers: { Authorization: 'Bearer key-of-that-tool' } }, null, 2),
      responseBody: JSON.stringify({ status: 'success', enabled: true, url: 'http://localhost:4318', percent: 100, headers: ['Authorization'] }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/traces \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"enabled": true, "url": "http://localhost:4318"}'`,
    },
    {
      method: 'POST',
      path: '/api/v1/audit/forwarding',
      description: 'Send new entries of the audit log to another place (admin key needed). format is opentelemetry, splunk, elasticsearch or json. While the place is away or this is off, entries wait in the log. GET shows the settings and how many were sent, wait or were lost; POST /api/v1/audit/forwarding/test sends a test.',
      requestBody: JSON.stringify({ enabled: true, format: 'splunk', url: 'https://splunk.example.com:8088', headers: { Authorization: 'Splunk token-of-the-collector' } }, null, 2),
      responseBody: JSON.stringify({ status: 'success', enabled: true, format: 'splunk', url: 'https://splunk.example.com:8088', headers: ['Authorization'], sends_to: 'https://splunk.example.com:8088/services/collector/event' }, null, 2),
      curlExample: `curl -X POST ${serverUrl}/api/v1/audit/forwarding \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY" \\
  -H "Content-Type: application/json" \\
  -d '{"enabled": true, "format": "opentelemetry", "url": "http://localhost:4318"}'`,
    },
    {
      method: 'GET',
      path: '/api/v1/audit',
      description: 'Who changed settings, keys, routes and models, and wrong API keys; newest first. Search with text, action, result, from and to; add format=csv for a spreadsheet. /api/v1/audit/check tells whether the log was changed. Needs the role viewer or higher.',
      responseBody: JSON.stringify({
        status: 'success',
        entries: [{
          time: '2026-01-30T09:12:44Z', action: 'key.create', target: 'Website chatbot', actor: 'admin',
          actor_name: 'Admin', address: '127.0.0.1', request_id: 'req_5f0c…', status: 201,
        }],
      }, null, 2),
      curlExample: `curl "${serverUrl}/api/v1/audit?limit=50" \\
  -H "Authorization: Bearer $SNAPLLM_API_KEY"`,
    },
  ];

  const CopyButton = ({ text, id }: { text: string; id: string }) => (
    <button
      onClick={() => copyToClipboard(text, id)}
      className="p-2 text-surface-500 hover:bg-surface-100 dark:hover:bg-surface-700 rounded transition-colors"
      title="Copy to clipboard"
    >
      {copiedId === id ? (
        <CheckCircle className="w-4 h-4 text-success-600" />
      ) : (
        <Copy className="w-4 h-4" />
      )}
    </button>
  );

  return (
    <div className="max-w-5xl">
      {/* Header */}
      <div className="mb-8">
        <div className="flex items-center gap-3 mb-2">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">API Docs</h1>
        </div>
        <p className="text-surface-600 dark:text-surface-300">
          Examples for the most used endpoints. The{' '}
          <a href={`${serverUrl}/api/v1/openapi.json`} target="_blank" rel="noreferrer"
            className="text-brand-600 dark:text-brand-400 underline">OpenAPI file</a>{' '}
          describes all of them. Import its address into Postman or Insomnia, or generate a client from it.
        </p>
      </div>

      {/* Server Info */}
      <div className="card p-6 mb-8">
        <div className="flex items-center gap-3 mb-4">
          <Server className="w-6 h-6 text-brand-600 dark:text-brand-400" />
          <h2 className="text-xl font-semibold text-surface-900 dark:text-white">Server Information</h2>
        </div>
        <div className="space-y-3">
          <div>
            <label className="text-sm font-medium text-surface-700 dark:text-surface-300 block mb-1">
              Base URL
            </label>
            <div className="flex items-center gap-2 bg-surface-100 dark:bg-surface-800 border border-surface-200 dark:border-surface-700 rounded-lg p-3">
              <code className="flex-1 min-w-0 break-all font-mono text-sm text-surface-900 dark:text-white">
                {serverUrl}
              </code>
              <CopyButton text={serverUrl} id="base-url" />
            </div>
          </div>
          <div className="text-sm text-surface-600 dark:text-surface-300">
            <p className="mb-2">
              <strong>OpenAI Compatibility:</strong> All endpoints under{' '}
              <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all text-brand-600 dark:text-brand-400">/v1/*</code>{' '}
              follow OpenAI API conventions
            </p>
            <p>
              <strong>Chain-of-Thought:</strong> Reasoning tags like{' '}
              <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">&lt;think&gt;</code> and{' '}
              <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">&lt;|channel|&gt;</code> are preserved
              in responses for AI systems
            </p>
          </div>
        </div>
      </div>

      {/* Endpoints */}
      <div className="space-y-6">
        {endpoints.map((endpoint, idx) => (
          <div
            key={idx}
            className="card overflow-hidden"
          >
            {/* Endpoint Header */}
            <div className="border-b border-surface-200 dark:border-surface-800 p-4">
              <div className="flex items-center gap-3 mb-2">
                <span
                  className={`px-3 py-1 rounded-md text-xs font-semibold ${
                    endpoint.method === 'GET'
                      ? 'bg-success-100 text-success-800 dark:bg-success-900/30 dark:text-success-300'
                      : 'bg-brand-100 text-brand-800 dark:bg-brand-900/30 dark:text-brand-300'
                  }`}
                >
                  {endpoint.method}
                </span>
                <code className="min-w-0 break-all text-sm font-mono text-surface-900 dark:text-white">
                  {endpoint.path}
                </code>
              </div>
              <p className="text-sm text-surface-600 dark:text-surface-300">{endpoint.description}</p>
            </div>

            {/* Endpoint Body */}
            <div className="p-4 space-y-4">
              {/* Request */}
              {endpoint.requestBody && (
                <div>
                  <div className="flex items-center justify-between mb-2">
                    <h3 className="text-sm font-semibold text-surface-700 dark:text-surface-300">Request Body</h3>
                    <CopyButton text={endpoint.requestBody} id={`req-${idx}`} />
                  </div>
                  <pre tabIndex={0} className="bg-surface-950 text-surface-100 p-4 rounded-lg overflow-x-auto text-xs">
                    <code>{endpoint.requestBody}</code>
                  </pre>
                </div>
              )}

              {/* Response */}
              {endpoint.responseBody && (
                <div>
                  <div className="flex items-center justify-between mb-2">
                    <h3 className="text-sm font-semibold text-surface-700 dark:text-surface-300">Response</h3>
                    <CopyButton text={endpoint.responseBody} id={`res-${idx}`} />
                  </div>
                  <pre tabIndex={0} className="bg-surface-950 text-surface-100 p-4 rounded-lg overflow-x-auto text-xs">
                    <code>{endpoint.responseBody}</code>
                  </pre>
                </div>
              )}

              {/* cURL Example */}
              <div>
                <div className="flex items-center justify-between mb-2">
                  <h3 className="text-sm font-semibold text-surface-700 dark:text-surface-300">cURL Example</h3>
                  <CopyButton text={endpoint.curlExample} id={`curl-${idx}`} />
                </div>
                <pre tabIndex={0} className="bg-surface-950 text-surface-100 p-4 rounded-lg overflow-x-auto text-xs">
                  <code>{endpoint.curlExample}</code>
                </pre>
              </div>
            </div>
          </div>
        ))}
      </div>

      {/* Footer Notes */}
      <div className="mt-8 p-6 card">
        <h2 className="text-lg font-semibold text-surface-900 dark:text-white mb-3">Integration Notes</h2>
        <ul className="space-y-2 text-sm text-surface-700 dark:text-surface-300">
          <li className="flex items-start gap-2">
            <span className="text-brand-600 dark:text-brand-400 font-bold">•</span>
            <span>
              <strong>OpenAI SDK Compatible:</strong> Use the OpenAI Python/JavaScript SDK by
              setting <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">base_url="{serverUrl}/v1"</code>
            </span>
          </li>
          <li className="flex items-start gap-2">
            <span className="text-brand-600 dark:text-brand-400 font-bold">•</span>
            <span>
              <strong>Streaming:</strong> Set <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">stream: true</code>{' '}
              for token-by-token responses using Server-Sent Events (SSE)
            </span>
          </li>
          <li className="flex items-start gap-2">
            <span className="text-brand-600 dark:text-brand-400 font-bold">•</span>
            <span>
              <strong>Chain-of-Thought:</strong> Reasoning tags are preserved. Filter display-side using{' '}
              <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">filterChainOfThought()</code> utility
            </span>
          </li>
          <li className="flex items-start gap-2">
            <span className="text-brand-600 dark:text-brand-400 font-bold">•</span>
            <span>
              <strong>Where a model runs:</strong> When loading, set{' '}
              <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">strategy</code> to "auto", "cpu" or "gpu"
            </span>
          </li>
          <li className="flex items-start gap-2">
            <span className="text-brand-600 dark:text-brand-400 font-bold">•</span>
            <span>
              <strong>Max Tokens:</strong> Chats end after 2,000 tokens if not specified. Set{' '}
              <code className="bg-surface-100 dark:bg-surface-800 px-1.5 py-0.5 rounded break-all">max_tokens</code> for shorter or longer
              answers (up to 32,768)
            </span>
          </li>
        </ul>
      </div>
    </div>
  );
}
