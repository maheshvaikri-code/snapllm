// ============================================================================
// SnapLLM - vPID L2 Context Management
// KV Cache Management for O(1) Context Injection
// ============================================================================

import React, { useState, useCallback, useMemo } from 'react';
import { useQuery, useMutation, useQueryClient } from '@tanstack/react-query';
import { Link } from 'react-router-dom';
import { motion } from 'framer-motion';
import {
  Database,
  Plus,
  Trash2,
  Send,
  Loader2,
  Copy,
  Check,
  RefreshCw,
  HardDrive,
  Cpu,
  Layers,
  MessageSquare,
  Search,
  Info,
  AlertCircle,
  XCircle,
  Hash,
  Target,
} from 'lucide-react';
import { MarkdownRenderer } from '../components/ui/MarkdownRenderer';
import {
  listModels,
  listContexts,
  getContextStats,
  ingestContext,
  queryContext,
  deleteContext,
  promoteContext,
  demoteContext,
  handleApiError,
  ContextQueryResponse,
  ContextQueryRequest,
  Context,
  ModelInfo,
} from '../lib/api';
import { megabytes, milliseconds } from '../lib/format';
import { localTextModels } from '../lib/modelRouting';
import Stat from '../components/Stat';
import { Alert, Button, IconButton, Badge, Card, Modal, SearchInput } from '../components/ui';

// ============================================================================
// Types
// ============================================================================

interface IngestFormData {
  name: string;
  model_id: string;
  content: string;
}

interface QueryFormData {
  query: string;
  max_tokens: number;
  temperature: number;
}

// ============================================================================
// Main Component
// ============================================================================

export default function Contexts() {
  const queryClient = useQueryClient();

  // State
  const [showIngestModal, setShowIngestModal] = useState(false);
  const [selectedContext, setSelectedContext] = useState<Context | null>(null);
  const [showQueryModal, setShowQueryModal] = useState(false);
  const [queryResult, setQueryResult] = useState<ContextQueryResponse | null>(null);
  const [searchQuery, setSearchQuery] = useState('');
  const [copiedId, setCopiedId] = useState<string | null>(null);
  const [actionError, setActionError] = useState<string | null>(null);
  const [notice, setNotice] = useState<string | null>(null);

  // Ingest form
  const [ingestForm, setIngestForm] = useState<IngestFormData>({
    name: '',
    model_id: '',
    content: '',
  });

  // Query form
  const [queryForm, setQueryForm] = useState<QueryFormData>({
    query: '',
    max_tokens: 512,
    temperature: 0.7,
  });

  // API Queries
  const { data: modelsData } = useQuery({
    queryKey: ['models'],
    queryFn: () => listModels(),
    refetchInterval: 10000,
  });

  const { data: contextList, isLoading: contextsLoading, refetch: refetchContexts } = useQuery({
    queryKey: ['contexts'],
    queryFn: () => listContexts(),
    refetchInterval: 5000,
  });

  const unreadable = contextList?.unreadable ?? 0;

  const { data: contextStats, refetch: refetchStats } = useQuery({
    queryKey: ['contextStats'],
    queryFn: getContextStats,
    refetchInterval: 5000,
  });

  const loadedModels = localTextModels(modelsData?.models);
  const chatSessions = contextStats?.chat_sessions ?? [];

  // Mutations
  const ingestMutation = useMutation({
    mutationFn: ingestContext,
    onSuccess: (data) => {
      queryClient.invalidateQueries({ queryKey: ['contexts'] });
      queryClient.invalidateQueries({ queryKey: ['contextStats'] });
      setNotice(data.reused || data.saved === false ? data.message : null);
      setShowIngestModal(false);
      setIngestForm({ name: '', model_id: '', content: '' });
    },
  });

  const queryMutation = useMutation({
    mutationFn: ({ contextId, request }: { contextId: string; request: ContextQueryRequest }) =>
      queryContext(contextId, request),
    onSuccess: (data) => {
      setQueryResult(data);
      queryClient.invalidateQueries({ queryKey: ['contexts'] });
      queryClient.invalidateQueries({ queryKey: ['contextStats'] });
    },
  });

  const deleteMutation = useMutation({
    mutationFn: deleteContext,
    onError: (error) => setActionError(handleApiError(error)),
    onSuccess: () => {
      setActionError(null);
      queryClient.invalidateQueries({ queryKey: ['contexts'] });
      queryClient.invalidateQueries({ queryKey: ['contextStats'] });
    },
  });

  const promoteMutation = useMutation({
    mutationFn: promoteContext,
    onError: (error) => setActionError(handleApiError(error)),
    onSuccess: () => {
      setActionError(null);
      queryClient.invalidateQueries({ queryKey: ['contexts'] });
      queryClient.invalidateQueries({ queryKey: ['contextStats'] });
    },
  });

  const demoteMutation = useMutation({
    mutationFn: demoteContext,
    onSuccess: () => {
      setActionError(null);
      queryClient.invalidateQueries({ queryKey: ['contexts'] });
      queryClient.invalidateQueries({ queryKey: ['contextStats'] });
    },
    onError: (error) => setActionError(handleApiError(error)),
  });

  // Filtered contexts
  const filteredContexts = useMemo(() => {
    if (!contextList?.contexts) return [];
    return contextList.contexts.filter((ctx) => {
      const search = searchQuery.toLowerCase();
      return ctx.id.toLowerCase().includes(search) || ctx.model_id.toLowerCase().includes(search) || !!ctx.name?.toLowerCase().includes(search);
    });
  }, [contextList, searchQuery]);

  // Handle ingest
  const handleIngest = () => {
    if (!ingestForm.model_id || !ingestForm.content.trim()) return;
    ingestMutation.mutate({
      name: ingestForm.name.trim() || undefined,
      model_id: ingestForm.model_id,
      content: ingestForm.content,
    });
  };

  // Handle query
  const handleQuery = () => {
    if (!selectedContext || !queryForm.query.trim()) return;
    queryMutation.mutate({
      contextId: selectedContext.id,
      request: {
        query: queryForm.query,
        max_tokens: queryForm.max_tokens,
        temperature: queryForm.temperature,
        chat_template_kwargs: { enable_thinking: false },
      },
    });
  };

  // Copy context ID
  const copyContextId = (id: string) => {
    navigator.clipboard.writeText(id);
    setCopiedId(id);
    setTimeout(() => setCopiedId(null), 2000);
  };

  // Open query modal
  const openQueryModal = (ctx: Context) => {
    setSelectedContext(ctx);
    setQueryResult(null);
    queryMutation.reset();
    setQueryForm({ query: '', max_tokens: 512, temperature: 0.7 });
    setShowQueryModal(true);
  };

  return (
    <div className="space-y-6">
      {/* Header */}
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div className="min-w-64 flex-1">
          <h1 className="text-2xl font-bold text-surface-900 dark:text-white">Contexts</h1>
          <p className="text-surface-500">
            One text that a chat model has read completely, ready for any number of questions. SnapLLM calls this vPID L2.
            To search many files, use <Link to="/documents" className="text-brand-600 dark:text-brand-400 underline">Documents</Link>.
          </p>
        </div>

        <div className="flex flex-wrap items-center gap-3">
          <Button variant="secondary" onClick={() => { refetchContexts(); refetchStats(); }}>
            <RefreshCw className="w-4 h-4" />
            Refresh
          </Button>
          <Button variant="primary" onClick={() => setShowIngestModal(true)}>
            <Plus className="w-4 h-4" />
            Add document
          </Button>
        </div>
      </div>

      {unreadable > 0 && (
        <Alert variant="warning" title={`${unreadable === 1 ? '1 document' : `${unreadable} documents`} cannot be opened`}>
          The key for these documents is missing, or their files are damaged. If you have a backup from the computer
          they come from, restore the part "Key for documents" on the <Link to="/settings" className="underline">Settings page</Link> and
          restart SnapLLM. Or add the documents again. Nothing was deleted.
        </Alert>
      )}

      {contextStats && contextStats.total_contexts > 0 && (
        <div className="grid grid-cols-2 lg:grid-cols-4 gap-4">
          <Stat label="Documents" value={contextStats.total_contexts} />
          <Stat label="In memory" value={contextStats.tier_stats.hot.count + contextStats.tier_stats.warm.count} note="Answer at once" />
          <Stat label="Only on disk" value={contextStats.tier_stats.cold.count} note="Loaded with the first question" />
          <Stat label="Space used" value={megabytes(contextStats.total_size_mb)} />
        </div>
      )}

      {contextStats && contextStats.total_contexts > 5 && (
        <SearchInput
          aria-label="Search documents" placeholder="Search by name, model or ID" value={searchQuery}
          onChange={(e) => setSearchQuery(e.target.value)}
        />
      )}

      {/* Context List */}
      <Card className="overflow-hidden">
        {notice && (
          <div role="status" className="m-4 flex items-center gap-2 rounded-lg bg-amber-50 px-3 py-2 text-sm text-amber-800 dark:bg-amber-900/20 dark:text-amber-200">
            <Info className="h-4 w-4 shrink-0" />
            <span>{notice}</span>
            <button className="ml-auto" onClick={() => setNotice(null)} aria-label="Dismiss message">
              <XCircle className="h-4 w-4" />
            </button>
          </div>
        )}
        {actionError && (
          <div role="alert" className="m-4 flex items-center gap-2 rounded-lg bg-red-50 px-3 py-2 text-sm text-red-700 dark:bg-red-900/20 dark:text-red-300">
            <AlertCircle className="h-4 w-4 shrink-0" />
            <span>{actionError}</span>
            <button className="ml-auto" onClick={() => setActionError(null)} aria-label="Dismiss error">
              <XCircle className="h-4 w-4" />
            </button>
          </div>
        )}
        <div className="p-4 border-b border-surface-200 dark:border-surface-700">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white flex items-center gap-2">
            <Layers className="w-5 h-5 text-purple-500" />
            Documents ({filteredContexts.length})
          </h2>
        </div>

        {contextsLoading ? (
          <div className="flex items-center justify-center py-12">
            <Loader2 className="w-8 h-8 animate-spin text-brand-500" />
          </div>
        ) : filteredContexts.length === 0 ? (
          <div className="text-center py-12">
            <Database className="w-12 h-12 text-surface-300 dark:text-surface-600 mx-auto mb-4" />
            {contextStats?.total_contexts ? (
              <p className="text-surface-600 dark:text-surface-400">No documents match your search</p>
            ) : (
              <>
                <p className="text-surface-600 dark:text-surface-400 mb-2">No documents yet</p>
                <p className="text-sm text-surface-500 mb-4 max-w-lg mx-auto">
                  Add a text once, then ask any number of questions about it. It stays on
                  disk after a restart. Chats are not listed here; they are under Recent chats.
                </p>
                <Button variant="primary" onClick={() => setShowIngestModal(true)}>
                  <Plus className="w-4 h-4" />
                  Add your first document
                </Button>
              </>
            )}
          </div>
        ) : (
          <div className="divide-y divide-surface-200 dark:divide-surface-700">
            {filteredContexts.map((ctx) => {
              return (
                <motion.div
                  key={ctx.id}
                  initial={{ opacity: 0 }}
                  animate={{ opacity: 1 }}
                  className="p-4 hover:bg-surface-50 dark:hover:bg-surface-800/50 transition-colors"
                >
                  <div className="flex flex-wrap items-center justify-between gap-3">
                    <div className="flex items-center gap-4">
                      {/* Context info */}
                      <div>
                        <div className="flex items-center gap-2">
                          <p className="font-medium text-surface-900 dark:text-white">
                            {ctx.name || ctx.id}
                          </p>
                          <button
                            onClick={() => copyContextId(ctx.id)}
                            aria-label={copiedId === ctx.id ? 'Copied' : `Copy the ID of ${ctx.name || ctx.id}`}
                            title="Copy the ID for API requests"
                            className="p-1 hover:bg-surface-200 dark:hover:bg-surface-700 rounded"
                          >
                            {copiedId === ctx.id ? (
                              <Check className="w-3.5 h-3.5 text-green-500" />
                            ) : (
                              <Copy className="w-3.5 h-3.5 text-surface-400" />
                            )}
                          </button>
                        </div>
                        <div className="flex flex-wrap items-center gap-3 text-sm text-surface-500">
                          <span className="flex items-center gap-1">
                            <Cpu className="w-3 h-3" />
                            {ctx.model_id}
                          </span>
                          <span className="flex items-center gap-1">
                            <Hash className="w-3 h-3" />
                            {ctx.token_count.toLocaleString()} tokens
                          </span>
                          <span className="flex items-center gap-1">
                            <HardDrive className="w-3 h-3" />
                            {ctx.storage_size_mb?.toFixed(1)} MB
                          </span>
                          <span className="flex items-center gap-1">
                            <Target className="w-3 h-3" />
                            {ctx.access_count || 0} {ctx.access_count === 1 ? 'question' : 'questions'}
                          </span>
                        </div>
                      </div>
                    </div>

                    {/* Actions */}
                    <div className="flex flex-wrap items-center gap-2">
                      <Badge variant={ctx.tier === 'cold' ? 'default' : 'success'}>
                        {ctx.tier === 'cold' ? 'On disk' : 'In memory'}
                      </Badge>

                      {ctx.saved === false && <Badge variant="warning">Not saved</Badge>}

                      {ctx.tier === 'cold' ? (
                        <Button
                          variant="secondary" size="sm" title="So that the first question starts faster"
                          onClick={() => promoteMutation.mutate(ctx.id)} disabled={promoteMutation.isPending}
                        >
                          Load into memory
                        </Button>
                      ) : (
                        <Button
                          variant="secondary" size="sm" title="Frees memory. The next question loads it again."
                          onClick={() => demoteMutation.mutate(ctx.id)} disabled={demoteMutation.isPending}
                        >
                          Move to disk
                        </Button>
                      )}

                      <Button variant="secondary" size="sm" onClick={() => openQueryModal(ctx)}>
                        <MessageSquare className="w-4 h-4" />
                        Ask
                      </Button>

                      <IconButton
                        icon={<Trash2 className="w-4 h-4 text-red-500" />}
                        label={`Delete ${ctx.name || ctx.id}`}
                        onClick={() => {
                          if (confirm(`Delete context "${ctx.name || ctx.id}"?`)) {
                            deleteMutation.mutate(ctx.id);
                          }
                        }}
                        disabled={deleteMutation.isPending}
                      />
                    </div>
                  </div>
                </motion.div>
              );
            })}
          </div>
        )}
      </Card>

      {/* Chat Cache */}
      <Card className="overflow-hidden">
        <div className="p-4 border-b border-surface-200 dark:border-surface-700">
          <h2 className="text-lg font-semibold text-surface-900 dark:text-white flex items-center gap-2">
            <MessageSquare className="w-5 h-5 text-sky-500" />
            Recent chats ({chatSessions.length})
          </h2>
          <p className="text-sm text-surface-500 mt-1">
            Recent conversations with up to two models stay in memory, so follow-ups start
            faster. The oldest ones make room for new chats.
          </p>
        </div>
        {chatSessions.length === 0 ? (
          <p className="p-4 text-sm text-surface-500">
            No conversation in memory. Send a message in Chat to start one.
          </p>
        ) : (
          <ul className="divide-y divide-surface-200 dark:divide-surface-700">
            {chatSessions.map((chat, index) => (
              <li key={`${chat.model_id}-${index}`} className="p-4 flex items-center justify-between gap-4">
                <div>
                  <p className="font-medium text-surface-900 dark:text-white">{chat.model_id}</p>
                  <p className="text-sm text-surface-500">
                    {chat.token_count.toLocaleString()} of {chat.context_size.toLocaleString()} tokens
                  </p>
                </div>
                <Badge variant={chat.in_use ? 'warning' : 'success'}>
                  {chat.in_use ? 'Replying' : 'In memory'}
                </Badge>
              </li>
            ))}
          </ul>
        )}
      </Card>

      {/* Ingest Modal */}
      <Modal
        isOpen={showIngestModal}
        onClose={() => setShowIngestModal(false)}
        title="Add a document"
      >
        <div className="space-y-4">
          <div>
            <label htmlFor="contexts-name-optional" className="block text-sm font-medium text-surface-700 dark:text-surface-300 mb-1">
              Name (optional)
            </label>
            <input id="contexts-name-optional"
              type="text"
              value={ingestForm.name}
              maxLength={255}
              onChange={(e) => setIngestForm({ ...ingestForm, name: e.target.value })}
              placeholder="e.g. Company handbook"
              className="w-full px-3 py-2 rounded-lg border border-surface-200 dark:border-surface-700 bg-surface-50 dark:bg-surface-800 text-sm focus:outline-none focus:ring-2 focus:ring-brand-500"
            />
          </div>

          <div>
            <label htmlFor="contexts-model" className="block text-sm font-medium text-surface-700 dark:text-surface-300 mb-1">
              Model *
            </label>
            <select id="contexts-model"
              value={ingestForm.model_id}
              onChange={(e) => setIngestForm({ ...ingestForm, model_id: e.target.value })}
              className="w-full px-3 py-2 rounded-lg border border-surface-200 dark:border-surface-700 bg-surface-50 dark:bg-surface-800 text-sm focus:outline-none focus:ring-2 focus:ring-brand-500"
            >
              <option value="">Select a model...</option>
              {loadedModels.map((model: ModelInfo) => (
                <option key={model.id} value={model.id}>{model.name}</option>
              ))}
            </select>
          </div>

          <div>
            <label htmlFor="contexts-content" className="block text-sm font-medium text-surface-700 dark:text-surface-300 mb-1">
              Text *
            </label>
            <textarea id="contexts-content"
              value={ingestForm.content}
              onChange={(e) => setIngestForm({ ...ingestForm, content: e.target.value })}
              placeholder="Paste the text here"
              rows={8}
              className="w-full px-3 py-2 rounded-lg border border-surface-200 dark:border-surface-700 bg-surface-50 dark:bg-surface-800 text-sm resize-none focus:outline-none focus:ring-2 focus:ring-brand-500"
            />
            <p className="text-xs text-surface-500 mt-1">
              ~{Math.ceil(ingestForm.content.length / 4)} tokens (estimated)
            </p>
          </div>

          <div className="flex items-center justify-between gap-4 pt-4 border-t border-surface-200 dark:border-surface-700">
            <p className="text-xs text-surface-500">
              The model reads the text once and keeps the result on disk. The
              Conversation Size in Settings limits how long it can be.
            </p>
            <div className="flex items-center gap-2 shrink-0 whitespace-nowrap">
              <Button variant="ghost" onClick={() => setShowIngestModal(false)}>
                Cancel
              </Button>
              <Button
                variant="primary"
                onClick={handleIngest}
                disabled={!ingestForm.model_id || !ingestForm.content.trim() || ingestMutation.isPending}
              >
                {ingestMutation.isPending ? (
                  <>
                    <Loader2 className="w-4 h-4 animate-spin" />
                    The model is reading...
                  </>
                ) : (
                  <>
                    <Plus className="w-4 h-4" />
                    Add document
                  </>
                )}
              </Button>
            </div>
          </div>

          {ingestMutation.isError && (
            <div className="p-3 rounded-lg bg-red-50 dark:bg-red-900/20 text-red-700 dark:text-red-300 text-sm flex items-start gap-2">
              <AlertCircle className="w-4 h-4 flex-shrink-0 mt-0.5" />
              <span>{handleApiError(ingestMutation.error)}</span>
            </div>
          )}
        </div>
      </Modal>

      {/* Query Modal */}
      <Modal
        isOpen={showQueryModal}
        onClose={() => setShowQueryModal(false)}
        title={`Ask about ${selectedContext?.name || selectedContext?.id}`}
        size="lg"
      >
        <div className="space-y-4">
          {/* Context Info */}
          <div className="p-3 rounded-lg bg-surface-50 dark:bg-surface-800 flex items-center gap-4">
            <div className="flex-1 text-sm">
              <span className="text-surface-500">Model:</span>{' '}
              <span className="font-medium text-surface-900 dark:text-white">{selectedContext?.model_id}</span>
              <span className="mx-2 text-surface-300">|</span>
              <span className="text-surface-500">Tokens:</span>{' '}
              <span className="font-medium text-surface-900 dark:text-white">{selectedContext?.token_count}</span>
            </div>
          </div>

          {/* Query Input */}
          <div>
            <label htmlFor="contexts-query" className="block text-sm font-medium text-surface-700 dark:text-surface-300 mb-1">
              Question
            </label>
            <textarea id="contexts-query"
              value={queryForm.query}
              onChange={(e) => setQueryForm({ ...queryForm, query: e.target.value })}
              placeholder="What do you want to know?"
              rows={4}
              className="w-full px-3 py-2 rounded-lg border border-surface-200 dark:border-surface-700 bg-surface-50 dark:bg-surface-800 text-sm resize-none focus:outline-none focus:ring-2 focus:ring-brand-500"
            />
          </div>

          {/* Settings */}
          <div className="grid grid-cols-2 gap-4">
            <div>
              <label htmlFor="contexts-max-tokens" className="block text-sm font-medium text-surface-700 dark:text-surface-300 mb-1">
                Longest answer: {queryForm.max_tokens} tokens
              </label>
              <input id="contexts-max-tokens"
                type="range"
                min="64"
                max="2048"
                step="64"
                value={queryForm.max_tokens}
                onChange={(e) => setQueryForm({ ...queryForm, max_tokens: parseInt(e.target.value) })}
                className="w-full accent-brand-500"
              />
            </div>
            <div>
              <label htmlFor="contexts-temperature" className="block text-sm font-medium text-surface-700 dark:text-surface-300 mb-1">
                Creativity: {queryForm.temperature.toFixed(1)}
              </label>
              <input id="contexts-temperature"
                type="range"
                min="0"
                max="2"
                step="0.1"
                value={queryForm.temperature}
                onChange={(e) => setQueryForm({ ...queryForm, temperature: parseFloat(e.target.value) })}
                className="w-full accent-brand-500"
              />
            </div>
          </div>

          {/* Submit */}
          <div className="flex justify-end gap-2">
            <Button variant="ghost" onClick={() => setShowQueryModal(false)}>
              Cancel
            </Button>
            <Button
              variant="primary"
              onClick={handleQuery}
              disabled={!queryForm.query.trim() || queryMutation.isPending}
            >
              {queryMutation.isPending ? (
                <>
                  <Loader2 className="w-4 h-4 animate-spin" />
                  Answering...
                </>
              ) : (
                <>
                  <Send className="w-4 h-4" />
                  Ask
                </>
              )}
            </Button>
          </div>

          {/* Query Result */}
          {queryResult && (
            <div className="mt-4 pt-4 border-t border-surface-200 dark:border-surface-700">
              <p className="mb-3 text-sm text-surface-500">
                {milliseconds(queryResult.latency_ms || queryResult.total_time_ms)} · {queryResult.usage?.generated_tokens || 0} tokens written
                {queryResult.cache_hit && ` · the ${(queryResult.usage?.context_tokens || 0).toLocaleString()} tokens of the document did not have to be read again`}
              </p>

              {queryResult.finish_reason === 'length' && (
                <div role="status" className="mb-3 p-3 rounded-lg bg-amber-50 dark:bg-amber-900/20 text-amber-800 dark:text-amber-200 text-sm flex items-start gap-2">
                  <AlertCircle className="w-4 h-4 flex-shrink-0 mt-0.5" />
                  <span>
                    {queryResult.cut_off_by === 'context_size'
                      ? 'The answer was cut off because the context is full. Raise Conversation Size in Settings.'
                      : 'The answer was cut off at the longest length you allow. Raise it to get more.'}
                  </span>
                </div>
              )}

              {/* Response */}
              <div className="p-4 rounded-lg bg-surface-50 dark:bg-surface-800">
                <MarkdownRenderer
                  content={queryResult.response}
                  className="text-sm"
                />
              </div>
            </div>
          )}

          {queryMutation.isError && (
            <div className="p-3 rounded-lg bg-red-50 dark:bg-red-900/20 text-red-700 dark:text-red-300 text-sm flex items-start gap-2">
              <AlertCircle className="w-4 h-4 flex-shrink-0 mt-0.5" />
              <span>{handleApiError(queryMutation.error)}</span>
            </div>
          )}
        </div>
      </Modal>
    </div>
  );
}
