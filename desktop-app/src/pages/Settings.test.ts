import { describe, expect, it } from 'vitest';
import { buildConfigUpdatePayload, mapConfigToForm, SettingsFormState } from './Settings';

const form: SettingsFormState = {
  host: '127.0.0.1',
  port: '6930',
  workspace_root: 'D:/SnapLLM/workspace',
  default_models_path: 'D:/Models',
  cors_enabled: true,
  timeout_seconds: '600',
  max_concurrent_requests: '8',
  max_active_inferences: '2',
  max_models: '10',
  default_ram_budget_mb: '16384',
  default_strategy: 'balanced',
  enable_gpu: true,
  cache_precision: 'fp4',
  chat_context_size: '16384',
  parallel_chats: '6',
  batch_parallel: '3',
  cloud_providers: false,
  chat_memory: '2',
  context_compaction: false,
  guess_ahead: false,
  save_replies: true,
  saved_replies_minutes: '30',
  saved_replies_mb: '128',
  compaction_percent: '60',
};

describe('settings persistence contract', () => {
  it('keeps the user-selected model path in the server update payload', () => {
    const payload = buildConfigUpdatePayload(form);
    expect(payload.workspace?.default_models_path).toBe('D:/Models');
    expect(payload.server?.max_active_inferences).toBe(2);
    expect(payload.runtime?.cache_precision).toBe('fp4');
    expect(payload.runtime?.chat_context_size).toBe(16384);
    expect(payload.runtime?.parallel_chats).toBe(6);
    expect(payload.runtime?.batch_parallel).toBe(3);
    expect(payload.runtime?.chat_memory).toBe(2);
    expect(payload.runtime?.context_compaction).toBe(false);
    expect(payload.runtime?.guess_ahead).toBe(false);
    expect(payload.runtime?.save_replies).toBe(true);
    expect(payload.runtime?.saved_replies_minutes).toBe(30);
    expect(payload.runtime?.saved_replies_mb).toBe(128);
    expect(payload.runtime?.compaction_percent).toBe(60);
  });

  it('does not send settings fixed by the server command line', () => {
    const payload = buildConfigUpdatePayload(form, ['host', 'port', 'workspace_root']);
    expect(payload.server).not.toHaveProperty('host');
    expect(payload.server).not.toHaveProperty('port');
    expect(payload.server?.timeout_seconds).toBe(600);
    expect(payload.workspace).toEqual({ default_models_path: 'D:/Models' });
  });

  it('edits saved values while the running server still uses the old ones', () => {
    const live = { host: '127.0.0.1', port: 6930, workspace_root: '/old', timeout_seconds: 600 };
    const mapped = mapConfigToForm({
      ...live, status: 'success', saved: { ...live, workspace_root: '/new', timeout_seconds: 900 },
    });
    expect(mapped.workspace_root).toBe('/new');
    expect(mapped.timeout_seconds).toBe('900');
    expect(mapped.cache_precision).toBe('fp8');
    expect(mapped.context_compaction).toBe(true);
  });
});
