import React from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import {
  AlertTriangle,
  CheckCircle2,
  Cpu,
  FolderOpen,
  HardDrive,
  Info,
  KeyRound,
  Network,
  Save,
  Server,
  Settings,
  Sparkles,
  RefreshCw,
  RotateCcw,
  XCircle,
} from 'lucide-react';
import {
  CachePrecision,
  ConfigResponse,
  ConfigUpdateRequest,
  getConfig,
  getConfigRecommendations,
  getRuntimeApiKey,
  getDefaultModelsPath,
  getDefaultWorkspacePath,
  getRuntimeApiKeyValidationError,
  handleApiError,
  isAuthenticationError,
  isPermissionError,
  requestServerRestart,
  setRuntimeApiKey,
  updateConfig,
  updateServerApiKey,
  waitForServerRestart,
  isTauriAvailable,
} from '../lib/api';
import { daemonCommand } from '../lib/daemon';
import BackupCard from '../components/BackupCard';
import { Alert, Badge, Button, Card, Input, Select, Toggle } from '../components/ui';

const STRATEGY_OPTIONS = [
  { value: 'balanced', label: 'Balanced (default)' },
  { value: 'conservative', label: 'Conservative' },
  { value: 'aggressive', label: 'Aggressive' },
  { value: 'performance', label: 'Performance' },
];

const PRECISION_OPTIONS: { value: CachePrecision; label: string }[] = [
  { value: 'fp8', label: 'FP8 (default, half of FP16)' },
  { value: 'fp16', label: 'FP16 (best quality, largest)' },
  { value: 'fp4', label: 'FP4 (smallest, lower quality)' },
];

export type SettingsFormState = {
  host: string;
  port: string;
  workspace_root: string;
  default_models_path: string;
  cors_enabled: boolean;
  timeout_seconds: string;
  max_concurrent_requests: string;
  max_active_inferences: string;
  max_models: string;
  default_ram_budget_mb: string;
  default_strategy: string;
  enable_gpu: boolean;
  cache_precision: CachePrecision;
  chat_context_size: string;
  parallel_chats: string;
  chat_memory: string;
  context_compaction: boolean;
  cloud_providers: boolean;
  compaction_percent: string;
};

const formatGb = (mb?: number) => {
  if (mb === null || mb === undefined) return 'N/A';
  return `${(mb / 1024).toFixed(1)} GB`;
};

const formatValue = (value?: string | number | boolean) => {
  if (value === null || value === undefined || value === '') return 'N/A';
  if (typeof value === 'boolean') return value ? 'Yes' : 'No';
  return String(value);
};

const isWindows = typeof navigator !== 'undefined' && navigator.userAgent.toLowerCase().includes('windows');
// Only an explicit Save while offline creates a draft. Earlier versions stored
// every visit under 'snapllm_settings_draft' and later sent those stale values
// to the server, so that key is discarded.
const SETTINGS_DRAFT_KEY = 'snapllm_settings_offline_draft';
const LEGACY_DRAFT_KEY = 'snapllm_settings_draft';

const readSettingsDraft = (): SettingsFormState | null => {
  try {
    localStorage.removeItem(LEGACY_DRAFT_KEY);
    const raw = localStorage.getItem(SETTINGS_DRAFT_KEY);
    return raw ? JSON.parse(raw) as SettingsFormState : null;
  } catch {
    return null;
  }
};

/** Edit the saved values: live ones may be older while a restart is pending. */
export const mapConfigToForm = (response: ConfigResponse): SettingsFormState => {
  const config = response.saved ?? response;
  const defaultWorkspaceBase = getDefaultWorkspacePath();
  const defaultModelsBase = getDefaultModelsPath();
  const defaultWorkspace = isWindows ? defaultWorkspaceBase.replace(/\//g, '\\') : defaultWorkspaceBase;
  const defaultModels = isWindows ? defaultModelsBase.replace(/\//g, '\\') : defaultModelsBase;

  return {
    host: config.host || '127.0.0.1',
    port: String(config.port ?? 6930),
    workspace_root: config.workspace_root || defaultWorkspace,
    default_models_path: config.default_models_path || defaultModels,
    cors_enabled: config.cors_enabled ?? true,
    timeout_seconds: String(config.timeout_seconds ?? 600),
    max_concurrent_requests: String(config.max_concurrent_requests ?? 8),
    max_active_inferences: String(config.max_active_inferences ?? 1),
    max_models: String(config.max_models ?? 10),
    default_ram_budget_mb: String(config.default_ram_budget_mb ?? 16384),
    default_strategy: config.default_strategy || 'balanced',
    enable_gpu: config.enable_gpu ?? true,
    cache_precision: config.cache_precision ?? 'fp8',
    chat_context_size: String(config.chat_context_size ?? 8192),
    parallel_chats: String(config.parallel_chats ?? 4),
    chat_memory: String(config.chat_memory ?? 1),
    context_compaction: config.context_compaction ?? true,
    cloud_providers: config.cloud_providers ?? false,
    compaction_percent: String(config.compaction_percent ?? 75),
  };
};

const parseInteger = (value: string) => {
  if (value.trim() === '') return null;
  const parsed = Number(value);
  if (!Number.isInteger(parsed)) return null;
  return parsed;
};

type SettingsErrors = Partial<Record<keyof SettingsFormState, string>>;

const validateForm = (values: SettingsFormState): SettingsErrors => {
  const errors: SettingsErrors = {};

  if (!values.host.trim()) {
    errors.host = 'Host is required.';
  }

  const port = parseInteger(values.port);
  if (port === null) {
    errors.port = 'Port must be an integer.';
  } else if (port < 1 || port > 65535) {
    errors.port = 'Port must be between 1 and 65535.';
  }

  if (!values.workspace_root.trim()) {
    errors.workspace_root = 'Workspace root is required.';
  }

  if (!values.default_models_path.trim()) {
    errors.default_models_path = 'Models path is required.';
  }

  const timeout = parseInteger(values.timeout_seconds);
  if (timeout === null) {
    errors.timeout_seconds = 'Timeout must be an integer.';
  } else if (timeout < 30 || timeout > 86400) {
    errors.timeout_seconds = 'Timeout must be between 30 and 86400 seconds.';
  }

  const maxConcurrent = parseInteger(values.max_concurrent_requests);
  if (maxConcurrent === null) {
    errors.max_concurrent_requests = 'Max concurrent requests must be an integer.';
  } else if (maxConcurrent < 1 || maxConcurrent > 128) {
    errors.max_concurrent_requests = 'Max concurrent requests must be between 1 and 128.';
  }

  const maxActive = parseInteger(values.max_active_inferences);
  if (maxActive === null) {
    errors.max_active_inferences = 'Simultaneous inference slots must be an integer.';
  } else if (maxActive < 1 || maxActive > (maxConcurrent ?? 1)) {
    errors.max_active_inferences = 'Slots must be between 1 and Max Concurrent Requests.';
  }

  const maxModels = parseInteger(values.max_models);
  if (maxModels === null) {
    errors.max_models = 'Max models must be an integer.';
  } else if (maxModels < 1 || maxModels > 64) {
    errors.max_models = 'Max models must be between 1 and 64.';
  }

  const ramBudget = parseInteger(values.default_ram_budget_mb);
  if (ramBudget === null) {
    errors.default_ram_budget_mb = 'RAM budget must be an integer.';
  } else if (ramBudget < 512 || ramBudget > 1048576) {
    errors.default_ram_budget_mb = 'RAM budget must be between 512 and 1048576 MB.';
  }

  const contextSize = parseInteger(values.chat_context_size);
  if (contextSize === null || contextSize < 2048 || contextSize > 32768) {
    errors.chat_context_size = 'Conversation size must be between 2048 and 32768 tokens.';
  }

  const parallelChats = parseInteger(values.parallel_chats);
  if (parallelChats === null || parallelChats < 1 || parallelChats > 16) {
    errors.parallel_chats = 'Chats at the same time must be between 1 and 16.';
  }

  const chatMemory = parseInteger(values.chat_memory);
  if (chatMemory === null || chatMemory < 1 || chatMemory > 16) {
    errors.chat_memory = 'Chat memory must be between 1 and 16 conversations.';
  }

  const compactionPercent = parseInteger(values.compaction_percent);
  if (compactionPercent === null || compactionPercent < 50 || compactionPercent > 90) {
    errors.compaction_percent = 'Compaction must start between 50 and 90 percent.';
  }

  if (!STRATEGY_OPTIONS.some((option) => option.value === values.default_strategy)) {
    errors.default_strategy = 'Select a valid default strategy.';
  }

  return errors;
};

/** Options fixed on the server's command line are left out: it rejects them. */
export const buildConfigUpdatePayload = (
  formState: SettingsFormState,
  managedFields: string[] = [],
): ConfigUpdateRequest => {
  const editable = <T extends object>(section: T): Partial<T> => Object.fromEntries(
    Object.entries(section).filter(([key]) => !managedFields.includes(key)),
  ) as Partial<T>;
  return {
    server: editable({
      host: formState.host.trim(),
      port: Number(formState.port),
      cors_enabled: formState.cors_enabled,
      timeout_seconds: Number(formState.timeout_seconds),
      max_concurrent_requests: Number(formState.max_concurrent_requests),
      max_active_inferences: Number(formState.max_active_inferences),
    }),
    workspace: editable({
      workspace_root: formState.workspace_root.trim(),
      default_models_path: formState.default_models_path.trim(),
    }),
    runtime: {
      max_models: Number(formState.max_models),
      default_ram_budget_mb: Number(formState.default_ram_budget_mb),
      default_strategy: formState.default_strategy,
      enable_gpu: formState.enable_gpu,
      cache_precision: formState.cache_precision,
      chat_context_size: Number(formState.chat_context_size),
      parallel_chats: Number(formState.parallel_chats),
      chat_memory: Number(formState.chat_memory),
      context_compaction: formState.context_compaction,
      cloud_providers: formState.cloud_providers,
      compaction_percent: Number(formState.compaction_percent),
    },
  };
};

export default function SettingsPage() {
  const queryClient = useQueryClient();
  const { data: config, error: configError, refetch: refetchConfig } = useQuery({
    queryKey: ['config'],
    queryFn: getConfig,
    refetchInterval: 5000,
    retry: false,
  });

  const { data: recommendations } = useQuery({
    queryKey: ['recommendations'],
    queryFn: getConfigRecommendations,
  });

  const [formState, setFormState] = React.useState<SettingsFormState | null>(() => readSettingsDraft());
  const [baseState, setBaseState] = React.useState<SettingsFormState | null>(null);
  const [errors, setErrors] = React.useState<SettingsErrors>({});
  const [saveMessage, setSaveMessage] = React.useState<string | null>(null);
  const [saveError, setSaveError] = React.useState<string | null>(null);
  const [apiKey, setApiKey] = React.useState('');
  const [apiKeyStatus, setApiKeyStatus] = React.useState<string | null>(null);
  const [apiKeyError, setApiKeyError] = React.useState<string | null>(null);
  const [showApiKey, setShowApiKey] = React.useState(false);
  const [daemonState, setDaemonState] = React.useState<string>('unknown');
  const [daemonError, setDaemonError] = React.useState<string | null>(null);
  const [daemonBusy, setDaemonBusy] = React.useState(false);
  const [restartMessage, setRestartMessage] = React.useState<string | null>(null);
  const [keyBusy, setKeyBusy] = React.useState(false);
  const [queuedDraft, setQueuedDraft] = React.useState(() => readSettingsDraft() !== null);
  const autoApplyInFlight = React.useRef(false);

  // React Query keeps the last good response after a failed poll.
  const isConnected = config?.status === 'success' && !configError;
  const authRequired = isAuthenticationError(configError);
  const features = config?.features || {};
  const managedFields = config?.launch_managed_fields ?? [];
  const restartFields = isConnected ? config?.restart_required_fields ?? [] : [];
  const keySource = config?.auth?.source;
  const canRotateKey = isConnected && keySource === 'generated';
  const canRestart = isTauriAvailable() || config?.restart_supported === true;
  const hintFor = (field: string, hint: string) => (
    managedFields.includes(field) ? 'Set by the command that starts the server' : hint
  );

  const refreshDaemonState = React.useCallback(async () => {
    if (!isTauriAvailable()) return;
    try {
      setDaemonState(await daemonCommand('status'));
      setDaemonError(null);
    } catch (error) {
      setDaemonState('unavailable');
      setDaemonError(String(error));
    }
  }, []);

  React.useEffect(() => { void refreshDaemonState(); }, [refreshDaemonState]);

  // Show the key this session connected with, so it can be copied elsewhere.
  React.useEffect(() => {
    if (isConnected) setApiKey((current) => current || getRuntimeApiKey());
  }, [isConnected]);

  const changeDaemonState = async (action: 'start' | 'stop') => {
    setDaemonBusy(true);
    setDaemonError(null);
    try {
      await daemonCommand(action);
      await refreshDaemonState();
    } catch (error) {
      setDaemonError(String(error));
    } finally {
      setDaemonBusy(false);
    }
  };

  const restartServer = async () => {
    if (!window.confirm(
      'Restart the server? Loaded models are released, and you will need to load them again. Ingested contexts stay on disk.',
    )) return;
    await restartNow();
  };

  const restartNow = async () => {
    setDaemonBusy(true);
    setDaemonError(null);
    setRestartMessage('Restarting the server…');
    try {
      if (isTauriAvailable()) {
        await daemonCommand('stop');
        await daemonCommand('start');
        await new Promise((resolve) => window.setTimeout(resolve, 500));
        await refreshDaemonState();
      } else {
        const { instance_id: previousInstance, port } = await requestServerRestart();
        // When the server also hosts this page, follow it to its new port.
        if (config && port !== config.port && window.location.port === String(config.port)) {
          await new Promise((resolve) => window.setTimeout(resolve, 3000));
          window.location.port = String(port);
          return;
        }
        await waitForServerRestart(previousInstance);
      }
      await queryClient.invalidateQueries();
      setRestartMessage('Server restarted. Saved settings are in effect.');
    } catch (error) {
      setRestartMessage(null);
      setDaemonError(handleApiError(error));
    } finally {
      setDaemonBusy(false);
    }
  };

  const updateMutation = useMutation({
    mutationFn: async (payload: ConfigUpdateRequest) => {
      const result = await updateConfig(payload);
      return { result, config: await getConfig() };
    },
    onSuccess: ({ result, config: latest }) => {
      setSaveError(null);
      setSaveMessage(`Settings saved to ${result.config_path || 'config.json'}.`);
      // The server normalizes paths, so show what it stored.
      const stored = mapConfigToForm(latest);
      setFormState(stored);
      setBaseState(stored);
      localStorage.removeItem(SETTINGS_DRAFT_KEY);
      setQueuedDraft(false);
      queryClient.setQueryData(['config'], latest);
    },
    onError: (error) => {
      setSaveMessage(null);
      setSaveError(handleApiError(error));
    },
  });

  const isDirty = React.useMemo(() => {
    if (!formState) return false;
    if (!baseState) return queuedDraft;
    return JSON.stringify(formState) !== JSON.stringify(baseState);
  }, [formState, baseState, queuedDraft]);

  const changedFields = React.useMemo(() => {
    if (!formState || !baseState) return [] as string[];
    return Object.keys(formState).filter((key) => {
      const typedKey = key as keyof SettingsFormState;
      return formState[typedKey] !== baseState[typedKey];
    });
  }, [formState, baseState]);

  React.useEffect(() => {
    if (!config) return;
    const nextForm = mapConfigToForm(config);
    const nextSerialized = JSON.stringify(nextForm);
    const baseSerialized = baseState ? JSON.stringify(baseState) : '';
    const shouldSync = !baseState || (!isDirty && nextSerialized !== baseSerialized);
    if (shouldSync) {
      setFormState(baseState ? nextForm : (formState || nextForm));
      setBaseState(nextForm);
      setErrors({});
    }
  }, [config, baseState, formState, isDirty]);

  const updateField = <K extends keyof SettingsFormState>(key: K, value: SettingsFormState[K]) => {
    setFormState((prev) => (prev ? { ...prev, [key]: value } : prev));
    if (errors[key]) {
      setErrors((prev) => ({ ...prev, [key]: undefined }));
    }
  };

  const handleDiscard = () => {
    if (baseState) {
      setFormState(baseState);
      setErrors({});
      setSaveError(null);
      setSaveMessage(null);
      setQueuedDraft(false);
      localStorage.removeItem(SETTINGS_DRAFT_KEY);
    }
  };

  /** Use an existing key in this app; the server's key does not change. */
  const handleApplyApiKey = async () => {
    const validationError = getRuntimeApiKeyValidationError(apiKey);
    if (validationError) {
      setApiKeyError(validationError);
      setApiKeyStatus(null);
      return;
    }
    setRuntimeApiKey(apiKey);
    setApiKeyError(null);
    setApiKeyStatus(null);
    const { error } = await refetchConfig();
    if (isAuthenticationError(error)) {
      setApiKeyError('The server did not accept this key.');
      return;
    }
    // Only admins can read the settings, but other keys are accepted as well
    if (error && !isPermissionError(error)) {
      setApiKeyError(handleApiError(error));
      return;
    }
    setApiKeyStatus('Connected. The key is kept for this session only.');
    void queryClient.invalidateQueries();
  };

  /** Change the key on the server: the typed one, or a generated one. */
  const changeServerKey = async (newKey?: string) => {
    const validationError = newKey === undefined ? null : getRuntimeApiKeyValidationError(newKey);
    if (validationError) {
      setApiKeyError(validationError);
      return;
    }
    if (!window.confirm('Replace the API key? Other apps using the current key stop working until you update them.')) return;
    setKeyBusy(true);
    setApiKeyError(null);
    setApiKeyStatus(null);
    try {
      setApiKey(await updateServerApiKey(newKey));
      setApiKeyStatus('New API key saved and in effect. Copy it to your other apps.');
    } catch (error) {
      setApiKeyError(handleApiError(error));
    } finally {
      setKeyBusy(false);
    }
  };

  const handleSave = () => {
    if (!formState) return;
    const validation = validateForm(formState);
    setErrors(validation);
    if (Object.keys(validation).length > 0) {
      setSaveError('Fix the highlighted fields before saving.');
      return;
    }
    if (!isConnected) {
      setSaveError(authRequired
        ? 'Enter the API key and connect, then save again.'
        : null);
      setSaveMessage(authRequired
        ? null
        : 'Draft saved locally. It will be applied automatically when the daemon reconnects.');
      if (!authRequired) {
        setQueuedDraft(true);
        localStorage.setItem(SETTINGS_DRAFT_KEY, JSON.stringify(formState));
      }
      return;
    }

    setSaveError(null);
    setSaveMessage(null);

    updateMutation.mutate(buildConfigUpdatePayload(formState, managedFields));
  };

  React.useEffect(() => {
    if (!isConnected || !queuedDraft || !formState || !baseState || !isDirty || autoApplyInFlight.current) return;
    const validation = validateForm(formState);
    if (Object.keys(validation).length > 0) return;
    autoApplyInFlight.current = true;
    // Try once. If the server rejects a value, the user corrects it and saves.
    setQueuedDraft(false);
    setSaveMessage('Daemon reconnected. Applying your saved settings…');
    updateMutation.mutate(buildConfigUpdatePayload(formState, config?.launch_managed_fields), {
      onSettled: () => { autoApplyInFlight.current = false; },
    });
  }, [baseState, config, formState, isConnected, isDirty, queuedDraft, updateMutation]);

  const featureRows = [
    { key: 'llm', label: 'LLM Inference', description: 'Text and chat generation', enabled: features.llm },
    { key: 'diffusion', label: 'Diffusion', description: 'Image generation', enabled: features.diffusion },
    { key: 'vision', label: 'Vision', description: 'Multimodal understanding', enabled: features.vision },
    { key: 'video', label: 'Video', description: 'Video generation', enabled: features.video },
  ];

  return (
    <div className="p-6 md:p-8 max-w-6xl mx-auto space-y-6">
      <div className="flex flex-col gap-4 lg:flex-row lg:items-start lg:justify-between">
        <div className="flex items-start gap-3">
          <div className="w-11 h-11 rounded-xl bg-gradient-to-br from-brand-500 to-ai-purple flex items-center justify-center">
            <Settings className="w-5 h-5 text-white" />
          </div>
          <div>
            <h1 className="text-3xl font-bold text-surface-900 dark:text-white">Server Settings</h1>
            <p className="text-surface-500">
              Edit the local SnapLLM server configuration and persist it to the config file.
            </p>
          </div>
        </div>
        <div className="flex flex-wrap items-center gap-2">
          <Badge variant={isConnected ? 'success' : 'warning'}>
            {isConnected ? 'Connected' : authRequired ? 'API key required' : 'Server offline'}
          </Badge>
          <Badge variant="default">/api/v1/config</Badge>
          {changedFields.length > 0 && (
            <Badge variant="warning">{changedFields.length} pending</Badge>
          )}
        </div>
      </div>

      <div className="flex flex-wrap items-center justify-between gap-3">
        <div className="text-sm text-surface-600 dark:text-surface-400">
          {config?.config_path ? (
            <span className="inline-flex items-center gap-2">
              <Info className="w-4 h-4" />
              Config file: <span className="font-mono text-surface-900 dark:text-surface-200">{config.config_path}</span>
            </span>
          ) : (
            <span className="inline-flex items-center gap-2">
              <Info className="w-4 h-4" />
              Config file path will be detected once the server reports it.
            </span>
          )}
        </div>
        <div className="flex flex-wrap items-center gap-2">
          <Button
            variant="secondary"
            size="sm"
            leftIcon={<RotateCcw className="w-4 h-4" />}
            onClick={handleDiscard}
            disabled={!isDirty || updateMutation.isPending}
          >
            Discard
          </Button>
          <Button
            variant="primary"
            size="sm"
            leftIcon={<Save className="w-4 h-4" />}
            onClick={handleSave}
            isLoading={updateMutation.isPending}
            disabled={!isDirty}
          >
            Save Changes
          </Button>
          {canRestart && (
            <Button
              variant="secondary"
              size="sm"
              leftIcon={<RefreshCw className="w-4 h-4" />}
              onClick={() => void restartServer()}
              isLoading={daemonBusy}
              disabled={!isConnected || isDirty}
              title={isDirty ? 'Save or discard your changes first' : undefined}
            >
              Restart Server
            </Button>
          )}
        </div>
      </div>

      {!isConnected && (
        <Alert variant="warning" title={authRequired ? 'API key required' : 'Server offline'}>
          {authRequired
            ? 'The server is running but needs its API key. Enter it under Connection below and choose Connect.'
            : 'The server is offline. You can edit values and Save Changes will keep a local draft until the daemon reconnects.'}
          <button className="ml-2 underline" onClick={() => void refetchConfig()}>Retry connection</button>
        </Alert>
      )}

      {isTauriAvailable() && (
        <Card className="flex flex-col gap-3 md:flex-row md:items-center md:justify-between">
          <div>
            <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Local daemon</h2>
            <p className="text-sm text-surface-500">Desktop controls for the SnapLLM API process on port 6930.</p>
            <p className="mt-1 text-xs font-mono text-surface-500" role="status">{daemonState}</p>
            {daemonError && <p className="mt-1 text-sm text-error-600 dark:text-error-400">{daemonError}</p>}
          </div>
          <div className="flex gap-2">
            <Button variant="primary" size="sm" onClick={() => void changeDaemonState('start')} isLoading={daemonBusy}>Start</Button>
            <Button variant="secondary" size="sm" onClick={() => void changeDaemonState('stop')} disabled={daemonBusy}>Stop</Button>
            <Button variant="secondary" size="sm" onClick={() => void refreshDaemonState()} disabled={daemonBusy}>Refresh</Button>
          </div>
        </Card>
      )}

      {saveError && (
        <Alert variant="error" title="Save failed">
          {saveError}
        </Alert>
      )}

      {saveMessage && (
        <Alert variant="success" title="Settings saved">
          {saveMessage}
        </Alert>
      )}

      {restartMessage && (
        <Alert variant={daemonBusy ? 'info' : 'success'} title="Server restart">{restartMessage}</Alert>
      )}

      {daemonError && !isTauriAvailable() && (
        <Alert variant="error" title="Restart failed">{daemonError}</Alert>
      )}

      {restartFields.length > 0 && !daemonBusy && (
        <Alert variant="info" title="Restart required">
          Saved, but not in effect yet: {restartFields.join(', ')}.{' '}
          {canRestart
            ? 'Choose Restart Server to apply.'
            : 'Stop the server and start it again to apply.'}
        </Alert>
      )}

      <div className="grid grid-cols-1 xl:grid-cols-3 gap-6">
        <div className="xl:col-span-2 space-y-6">
          <Card className="space-y-5">
            <div className="flex items-center justify-between">
              <div>
                <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Connection</h2>
                <p className="text-sm text-surface-500">Network settings for the local API server.</p>
              </div>
              <Badge variant="info">Restart required</Badge>
            </div>
            <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
              <Input
                label="Host"
                value={formState?.host || ''}
                onChange={(event) => updateField('host', event.target.value)}
                error={errors.host}
                hint={hintFor('host', 'Requires server restart')}
                disabled={managedFields.includes('host')}
                leftIcon={<Network className="w-4 h-4" />}
              />
              <Input
                label="Port"
                type="number"
                value={formState?.port || ''}
                onChange={(event) => updateField('port', event.target.value)}
                error={errors.port}
                hint={hintFor('port', 'Requires server restart')}
                disabled={managedFields.includes('port')}
                leftIcon={<Server className="w-4 h-4" />}
                min={1}
                max={65535}
              />
              <Input
                label="Request Timeout (seconds)"
                type="number"
                value={formState?.timeout_seconds || ''}
                onChange={(event) => updateField('timeout_seconds', event.target.value)}
                error={errors.timeout_seconds}
                hint="Requires server restart"
                min={30}
                max={86400}
              />
              <Input
                label="Max Concurrent Requests"
                type="number"
                value={formState?.max_concurrent_requests || ''}
                onChange={(event) => updateField('max_concurrent_requests', event.target.value)}
                error={errors.max_concurrent_requests}
                hint="Requires server restart"
                min={1}
                max={128}
              />
              <Input
                label="Simultaneous Inference Slots"
                type="number"
                value={formState?.max_active_inferences || ''}
                onChange={(event) => updateField('max_active_inferences', event.target.value)}
                error={errors.max_active_inferences}
                hint="For images, contexts and different models. Chats with one model share a slot."
                leftIcon={<Cpu className="w-4 h-4" />}
                min={1}
                max={parseInteger(formState?.max_concurrent_requests || '128') || 128}
              />
            </div>
            <div className="space-y-2">
              <div className="flex flex-col gap-2 md:flex-row md:items-end">
                <div className="flex-1">
                  <Input
                    label="API Key"
                    type={showApiKey ? 'text' : 'password'}
                    value={apiKey}
                    onChange={(event) => {
                      setApiKey(event.target.value);
                      setApiKeyError(null);
                      setApiKeyStatus(null);
                    }}
                    error={apiKeyError || undefined}
                    hint={keySource === 'none'
                      ? 'Not needed: this server only accepts connections from this computer.'
                      : keySource === 'environment'
                        ? 'Set by SNAPLLM_API_KEY. Change it there and restart the server.'
                        : canRotateKey
                          ? '32 or more characters, no spaces. A new key takes effect immediately.'
                          : 'The key the server printed when it started, or your SNAPLLM_API_KEY.'}
                    disabled={keySource === 'none' && !authRequired}
                    leftIcon={<KeyRound className="w-4 h-4" />}
                    autoComplete="off"
                  />
                </div>
                <div className="flex gap-2">
                  <Button
                    variant="secondary"
                    onClick={() => setShowApiKey((visible) => !visible)}
                    disabled={!apiKey}
                  >
                    {showApiKey ? 'Hide' : 'Show'}
                  </Button>
                  <Button
                    variant="secondary"
                    onClick={() => {
                      if (apiKey) void navigator.clipboard?.writeText(apiKey);
                      setApiKeyStatus('API key copied to the clipboard.');
                    }}
                    disabled={!apiKey}
                  >
                    Copy
                  </Button>
                  {authRequired && (
                    <Button variant="primary" onClick={() => void handleApplyApiKey()} disabled={!apiKey}>
                      Connect
                    </Button>
                  )}
                  {canRotateKey && (
                    <>
                      <Button
                        variant="secondary"
                        onClick={() => void changeServerKey(apiKey)}
                        disabled={keyBusy || !apiKey || apiKey === getRuntimeApiKey()}
                      >
                        Save Key
                      </Button>
                      <Button variant="secondary" onClick={() => void changeServerKey()} disabled={keyBusy}>
                        Generate New Key
                      </Button>
                    </>
                  )}
                </div>
              </div>
              {apiKeyStatus && (
                <p className="text-sm text-success-600 dark:text-success-400" role="status">
                  {apiKeyStatus}
                </p>
              )}
            </div>
            <Toggle
              checked={formState?.cors_enabled ?? true}
              onChange={(value) => updateField('cors_enabled', value)}
              label="Enable CORS"
              description="Allow browser clients to access the API from other origins. Requires restart."
            />
          </Card>

          <Card className="space-y-5">
            <div>
              <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Workspace & Models</h2>
              <p className="text-sm text-surface-500">Folders on the computer running the server.</p>
              <p className="mt-1 text-xs text-surface-500">
                In Docker, use paths inside the container, such as <code className="font-mono">/models</code> or a folder below it.
                To use another host folder, set <code className="font-mono">SNAPLLM_HOST_MODELS_PATH</code> and recreate the container.
              </p>
            </div>
            <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
              <Input
                label="Workspace Root"
                value={formState?.workspace_root || ''}
                onChange={(event) => updateField('workspace_root', event.target.value)}
                error={errors.workspace_root}
                hint={hintFor('workspace_root', 'Requires server restart')}
                disabled={managedFields.includes('workspace_root')}
                leftIcon={<HardDrive className="w-4 h-4" />}
              />
              <Input
                label="Default Models Path"
                value={formState?.default_models_path || ''}
                onChange={(event) => updateField('default_models_path', event.target.value)}
                error={errors.default_models_path}
                hint="Takes effect when saved. The folder must already exist."
                leftIcon={<FolderOpen className="w-4 h-4" />}
              />
            </div>
            <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
              <Input
                label="Max Models"
                type="number"
                value={formState?.max_models || ''}
                onChange={(event) => updateField('max_models', event.target.value)}
                error={errors.max_models}
                hint="UI limit for concurrent models"
                min={1}
                max={64}
              />
              <Input
                label="Default RAM Budget (MB)"
                type="number"
                value={formState?.default_ram_budget_mb || ''}
                onChange={(event) => updateField('default_ram_budget_mb', event.target.value)}
                error={errors.default_ram_budget_mb}
                hint="Helps size model cache allocations"
                min={512}
                max={1048576}
              />
            </div>
            <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
              <Select
                label="Default Strategy"
                options={STRATEGY_OPTIONS}
                value={formState?.default_strategy || 'balanced'}
                onChange={(event) => updateField('default_strategy', event.target.value)}
                error={errors.default_strategy}
                hint="Used when loading new models"
              />
              <Select
                label="Cache Precision"
                options={PRECISION_OPTIONS}
                value={formState?.cache_precision || 'fp8'}
                onChange={(event) => updateField('cache_precision', event.target.value as CachePrecision)}
                hint="Memory used per conversation. Applies to the next request; reload vision models. Model files keep their own precision."
              />
              <div className="flex items-center">
                <Toggle
                  checked={formState?.enable_gpu ?? true}
                  onChange={(value) => updateField('enable_gpu', value)}
                  label="GPU Enabled"
                  description="Defaults to GPU if available"
                />
              </div>
            </div>
            <div className="border-t border-surface-200 dark:border-surface-700 pt-4 space-y-4">
              <Toggle
                checked={formState?.cloud_providers ?? false}
                onChange={(value) => updateField('cloud_providers', value)}
                label="Allow Cloud Providers"
                description="When off, SnapLLM sends no chat to a provider on the internet, whatever routes and API keys say. Connect providers on the Servers page."
              />
              <Toggle
                checked={formState?.context_compaction ?? true}
                onChange={(value) => updateField('context_compaction', value)}
                label="Context Compaction"
                description="Summarize older messages when a chat gets long. When off, the oldest messages are left out once the chat is full."
              />
              <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
                <Input
                  label="Conversation Size (tokens)"
                  type="number"
                  min={2048}
                  max={32768}
                  value={formState?.chat_context_size || ''}
                  onChange={(event) => updateField('chat_context_size', event.target.value)}
                  error={errors.chat_context_size}
                  hint="How much of a chat or an ingested document the model can see. Larger sizes use more memory."
                />
                <Input
                  label="Compact When Full (%)"
                  type="number"
                  min={50}
                  max={90}
                  value={formState?.compaction_percent || ''}
                  onChange={(event) => updateField('compaction_percent', event.target.value)}
                  error={errors.compaction_percent}
                  disabled={!(formState?.context_compaction ?? true)}
                  hint="Lower values compact sooner."
                />
                <Input
                  label="Chats at the Same Time"
                  type="number"
                  min={1}
                  max={16}
                  value={formState?.parallel_chats || ''}
                  onChange={(event) => updateField('parallel_chats', event.target.value)}
                  error={errors.parallel_chats}
                  hint="Per model. More chats are answered together; each one is a little slower."
                />
                <Input
                  label="Chat Memory (full conversations)"
                  type="number"
                  min={1}
                  max={16}
                  value={formState?.chat_memory || ''}
                  onChange={(event) => updateField('chat_memory', event.target.value)}
                  error={errors.chat_memory}
                  hint="Shared by all chats with a model. Raise it if long chats have to wait; it uses more GPU memory."
                />
              </div>
            </div>
          </Card>

          <Card className="space-y-4">
            <div className="flex items-center justify-between">
              <div>
                <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Recommended Targets</h2>
                <p className="text-sm text-surface-500">Hardware-aware guidance from the server.</p>
              </div>
              <Badge variant="info">Advisory</Badge>
            </div>
            <div className="grid grid-cols-2 gap-4">
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800">
                <p className="text-xs text-surface-500">RAM Budget</p>
                <p className="text-lg font-semibold text-surface-900 dark:text-white">
                  {formatGb(recommendations?.recommended_ram_budget_mb)}
                </p>
              </div>
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800">
                <p className="text-xs text-surface-500">Strategy</p>
                <p className="text-lg font-semibold text-surface-900 dark:text-white capitalize">
                  {formatValue(recommendations?.recommended_strategy)}
                </p>
              </div>
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800">
                <p className="text-xs text-surface-500">System RAM</p>
                <p className="text-lg font-semibold text-surface-900 dark:text-white">
                  {formatValue(recommendations?.total_ram_gb ? `${recommendations.total_ram_gb.toFixed(1)} GB` : undefined)}
                </p>
              </div>
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800">
                <p className="text-xs text-surface-500">Max Concurrent Models</p>
                <p className="text-lg font-semibold text-surface-900 dark:text-white">
                  {formatValue(recommendations?.max_concurrent_models)}
                </p>
              </div>
            </div>
          </Card>
        </div>

        <div className="space-y-6">
          <Card variant="gradient" padding="lg" className="border border-brand-200/60 dark:border-brand-800/60">
            <div className="flex items-start gap-3">
              <div className="w-10 h-10 rounded-lg bg-brand-100 dark:bg-brand-900/30 flex items-center justify-center">
                <Info className="w-5 h-5 text-brand-600 dark:text-brand-400" />
              </div>
              <div>
                <p className="text-sm font-semibold text-surface-900 dark:text-white">Configuration details</p>
                <p className="text-sm text-surface-600 dark:text-surface-400">
                  Updates are written to the config file and applied immediately when possible. Fields
                  marked as restart-required will take effect after restarting the server.
                </p>
              </div>
            </div>
          </Card>

          <BackupCard
            disabled={!isConnected || daemonBusy}
            canRestart={canRestart}
            onRestart={restartNow}
          />

          <Card className="space-y-4">
            <div className="flex items-center justify-between">
              <div>
                <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Feature Flags</h2>
                <p className="text-sm text-surface-500">Capabilities detected in the running build.</p>
              </div>
              <Badge variant="default">Runtime</Badge>
            </div>
            <div className="grid grid-cols-1 gap-3">
              {featureRows.map((feature) => {
                const enabled = feature.enabled === true;
                const disabled = feature.enabled === false;
                return (
                  <div key={feature.key} className="flex items-center justify-between p-3 rounded-lg border border-surface-200 dark:border-surface-700">
                    <div className="flex items-center gap-3">
                      <div className={`w-9 h-9 rounded-lg flex items-center justify-center ${enabled ? 'bg-success-100 dark:bg-success-900/30' : disabled ? 'bg-error-100 dark:bg-error-900/30' : 'bg-surface-100 dark:bg-surface-800'}`}>
                        {enabled ? (
                          <CheckCircle2 className="w-4 h-4 text-success-600 dark:text-success-400" />
                        ) : disabled ? (
                          <XCircle className="w-4 h-4 text-error-600 dark:text-error-400" />
                        ) : (
                          <AlertTriangle className="w-4 h-4 text-surface-400" />
                        )}
                      </div>
                      <div>
                        <p className="text-sm font-medium text-surface-900 dark:text-white">{feature.label}</p>
                        <p className="text-xs text-surface-500">{feature.description}</p>
                      </div>
                    </div>
                    <Badge variant={enabled ? 'success' : disabled ? 'error' : 'default'}>
                      {enabled ? 'Enabled' : disabled ? 'Disabled' : 'Unknown'}
                    </Badge>
                  </div>
                );
              })}
            </div>
          </Card>

          <Card className="space-y-4">
            <div className="flex items-center justify-between">
              <div>
                <h2 className="text-lg font-semibold text-surface-900 dark:text-white">Build Highlights</h2>
                <p className="text-sm text-surface-500">What this local build is optimized for.</p>
              </div>
            </div>
            <div className="grid grid-cols-1 gap-3">
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800 flex items-center gap-3">
                <div className="w-9 h-9 rounded-lg bg-brand-100 dark:bg-brand-900/30 flex items-center justify-center">
                  <Cpu className="w-4 h-4 text-brand-600 dark:text-brand-400" />
                </div>
                <div>
                  <p className="text-sm font-medium text-surface-900 dark:text-white">LLM + vPID</p>
                  <p className="text-xs text-surface-500">Multi-model orchestration</p>
                </div>
              </div>
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800 flex items-center gap-3">
                <div className="w-9 h-9 rounded-lg bg-warning-100 dark:bg-warning-900/30 flex items-center justify-center">
                  <Sparkles className="w-4 h-4 text-warning-600 dark:text-warning-400" />
                </div>
                <div>
                  <p className="text-sm font-medium text-surface-900 dark:text-white">Vision + Diffusion</p>
                  <p className="text-xs text-surface-500">Image understanding and generation</p>
                </div>
              </div>
              <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800 flex items-center gap-3">
                <div className="w-9 h-9 rounded-lg bg-success-100 dark:bg-success-900/30 flex items-center justify-center">
                  <Server className="w-4 h-4 text-success-600 dark:text-success-400" />
                </div>
                <div>
                  <p className="text-sm font-medium text-surface-900 dark:text-white">Local API</p>
                  <p className="text-xs text-surface-500">Loopback by default; API key supported</p>
                </div>
              </div>
            </div>
          </Card>
        </div>
      </div>
    </div>
  );
}
