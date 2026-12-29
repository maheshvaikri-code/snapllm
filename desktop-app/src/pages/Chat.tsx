// ============================================================================
// SnapLLM - Chat Interface
// Premium AI Chat Experience with Real-time Streaming
// ============================================================================

import React, { useState, useEffect, useRef, useMemo, useCallback } from 'react';
import { flushSync } from 'react-dom';
import { useQuery, useMutation } from '@tanstack/react-query';
import { useLocation } from 'react-router-dom';
import { motion, AnimatePresence } from 'framer-motion';
import { clsx } from 'clsx';
import {
  Send,
  Bot,
  User,
  Settings2,
  Sparkles,
  Copy,
  Check,
  RotateCcw,
  Download,
  Upload,
  Plus,
  ChevronDown,
  ChevronRight,
  Sliders,
  Zap,
  Clock,
  MessageSquare,
  Cpu,
  Brain,
  Wand2,
  Target,
  Shuffle,
  History,
  Star,
  StarOff,
  MoreVertical,
  Edit3,
  Share2,
  Bookmark,
  ThumbsUp,
  ThumbsDown,
  RefreshCw,
  PanelRightOpen,
  PanelRightClose,
  ImagePlus,
  X,
  StopCircle,
  PlayCircle,
  Code2,
  FileText,
  Hash,
  AlertCircle,
  Eye,
  EyeOff,
  Lightbulb,
  ChevronUp,
  Layers,
  Radio,
} from 'lucide-react';
import { listCollections, listModels, sendChatMessage, StreamingClient, StreamToken, callTool, handleApiError, listTools, type FoundPassage } from '../lib/api';
import { addCallParts, denyOpenCalls, endLostCalls, isSettled, messagesForModel, MOST_TOOLS, readArguments, resultText, type ToolCall } from '../lib/tools';
import ToolCalls from '../components/ToolCalls';
import FirstModel from '../components/FirstModel';
import { AnswerPassages } from '../components/PassageList';
import { loadedChatModels, maySeePictures, resolveLoadedModelId } from '../lib/modelRouting';
import { MOST_IN_MESSAGE, draft, keepPictures, messagesWithPictures, readPicture, withKeptPictures, withoutPictures } from '../lib/pictures';
import { filterChainOfThought, extractChainOfThought, hasChainOfThought } from '../utils/chainOfThought';
import { speed } from '../lib/format';
import { useModelStore, useChatStore, useAppStore } from '../store';
import { Button, IconButton, Badge, Avatar, Card, Tooltip, Toggle, Slider, Textarea } from '../components/ui';
import { MarkdownRenderer } from '../components/ui/MarkdownRenderer';

// ============================================================================
// Types
// ============================================================================

interface Message {
  id: string;
  role: 'user' | 'assistant' | 'system';
  content: string;
  timestamp: Date;
  tokensPerSecond?: number;
  totalTokens?: number;
  latencyMs?: number;
  modelId?: string;
  pictures?: string[];       // As data URLs. Only their number is saved
  lostPictures?: number;
  feedback?: 'positive' | 'negative' | null;
  isStreaming?: boolean;
  thinking?: string | null;  // Extended thinking content
  reasoning?: string[];      // Chain-of-thought reasoning steps
  // vPID L2 Context metrics
  cacheHit?: boolean;
  contextTokens?: number;
  speedup?: string;
  savedReply?: boolean;
  sources?: FoundPassage[];  // Passages of documents that the model got
  toolCalls?: ToolCall[];    // What the model wants to do
}

interface Conversation {
  id: string;
  title: string;
  messages: Message[];
  modelId: string;
  createdAt: Date;
  updatedAt: Date;
  starred: boolean;
}

interface GenerationSettings {
  max_tokens: number;
  temperature: number;
  top_p: number;
  top_k: number;
  repeat_penalty: number;
  presence_penalty: number;
  frequency_penalty: number;
  seed: number;
  system_prompt: string;
  filter_chain_of_thought: boolean;
  enable_extended_thinking: boolean;
  thinking_budget_tokens: number;
  use_streaming: boolean;
  use_context_cache: boolean; // vPID L2: Enable KV cache for O(1) context lookups
}

// ============================================================================
// Presets
// ============================================================================

const PRESETS = {
  balanced: {
    name: 'Balanced',
    icon: Target,
    description: 'Good balance of creativity and coherence',
    settings: { temperature: 0.7, top_p: 0.95, top_k: 40, repeat_penalty: 1.1 },
  },
  creative: {
    name: 'Creative',
    icon: Sparkles,
    description: 'More varied and creative responses',
    settings: { temperature: 1.0, top_p: 0.95, top_k: 50, repeat_penalty: 1.05 },
  },
  precise: {
    name: 'Precise',
    icon: Target,
    description: 'Focused and deterministic output',
    settings: { temperature: 0.3, top_p: 0.9, top_k: 20, repeat_penalty: 1.15 },
  },
  code: {
    name: 'Code',
    icon: Code2,
    description: 'Optimized for code generation',
    settings: { temperature: 0.2, top_p: 0.95, top_k: 30, repeat_penalty: 1.0 },
  },
};

// ============================================================================
// Main Component
// ============================================================================

export default function Chat() {
  const { models, activeModelId } = useModelStore();
  const { theme } = useAppStore();

  // Local state
  const [conversations, setConversations] = useState<Conversation[]>([]);
  const [activeConversationId, setActiveConversationId] = useState<string | null>(null);
  const [messages, setMessages] = useState<Message[]>([]);
  const [input, setInput] = useState('');
  const [selectedModel, setSelectedModel] = useState(activeModelId || '');
  const [showSettings, setShowSettings] = useState(false);
  // On a phone it would cover the chat
  const [showHistory, setShowHistory] = useState(() => window.innerWidth >= 768);
  useEffect(() => {   // The list would cover the chat when a window gets narrow
    const narrow = window.matchMedia('(max-width: 767px)');
    const follow = () => setShowHistory(!narrow.matches);
    narrow.addEventListener('change', follow);
    return () => narrow.removeEventListener('change', follow);
  }, []);
  const [copiedMessageId, setCopiedMessageId] = useState<string | null>(null);
  const [editingMessageId, setEditingMessageId] = useState<string | null>(null);
  const [activePreset, setActivePreset] = useState<string>('balanced');

  const messagesEndRef = useRef<HTMLDivElement>(null);
  const inputRef = useRef<HTMLTextAreaElement>(null);

  // Generation settings - streaming disabled by default (server uses SSE, not WebSocket)
  const [settings, setSettings] = useState<GenerationSettings>({
    max_tokens: 2048,
    temperature: 0.7,
    top_p: 0.95,
    top_k: 40,
    repeat_penalty: 1.1,
    presence_penalty: 0.0,
    frequency_penalty: 0.0,
    seed: -1,
    system_prompt: 'You are a helpful, harmless, and honest AI assistant.',
    filter_chain_of_thought: true,
    enable_extended_thinking: false,
    thinking_budget_tokens: 1024,
    use_streaming: true,  // SSE streaming enabled - shows live tok/s
    use_context_cache: true, // vPID L2 enabled - O(1) context lookups
  });

  // Streaming state
  const [streamingClient] = useState(() => new StreamingClient());
  const [streamingText, setStreamingText] = useState('');
  const [isStreaming, setIsStreaming] = useState(false);
  const [streamingMetrics, setStreamingMetrics] = useState({
    startTime: 0,
    tokenCount: 0,
    tokensPerSecond: 0,
  });

  // Refs to maintain current values in async callbacks (prevents stale closure issues)
  const streamingTextRef = useRef('');
  const streamingMetricsRef = useRef({ startTime: 0, tokenCount: 0 });
  const streamingSourcesRef = useRef<FoundPassage[] | undefined>(undefined);
  const streamingCallsRef = useRef<ToolCall[]>([]);
  const onCompleteCalledRef = useRef(false);
  /** What "Answer again" took away, to put it back if there is no new answer */
  const replacedRef = useRef<Message[]>([]);
  /** The conversation was left before the whole answer arrived */
  const nobodyWaits = useRef(false);
  const putBack = useCallback(() => {
    const replaced = replacedRef.current;
    replacedRef.current = [];
    if (replaced.length > 0) setMessages(prev => [...prev.slice(0, -1), ...replaced]);
  }, []);

  // Expanded thinking state (which message's thinking is expanded)
  const [expandedThinking, setExpandedThinking] = useState<Set<string>>(new Set());

  // LocalStorage keys
  const STORAGE_KEYS = {
    messages: 'snapllm_chat_messages',
    conversations: 'snapllm_conversations',
    activeConversation: 'snapllm_active_conversation',
    collection: 'snapllm_chat_documents',
    tools: 'snapllm_chat_tools',
  };

  // Load persisted data on mount
  useEffect(() => {
    try {
      const savedMessages = localStorage.getItem(STORAGE_KEYS.messages);
      const savedConversations = localStorage.getItem(STORAGE_KEYS.conversations);
      const savedActiveConv = localStorage.getItem(STORAGE_KEYS.activeConversation);

      if (savedMessages) {
        const parsed = JSON.parse(savedMessages);
        // Restore Date objects
        const restored = parsed.map((m: any) => withKeptPictures({
          ...endLostCalls(m),
          timestamp: new Date(m.timestamp),
        }));
        setMessages(restored);
      }

      if (savedConversations) {
        const parsed = JSON.parse(savedConversations);
        const restored = parsed.map((c: any) => ({
          ...c,
          createdAt: new Date(c.createdAt),
          updatedAt: new Date(c.updatedAt),
          messages: c.messages.map((m: any) => withKeptPictures({
            ...endLostCalls(m),
            timestamp: new Date(m.timestamp),
          })),
        }));
        setConversations(restored);
      }

      if (savedActiveConv) {
        setActiveConversationId(savedActiveConv);
      }
    } catch (error) {
      console.error('[Chat] Error loading persisted data:', error);
    }
  }, []);

  // Persist messages when they change
  useEffect(() => {
    if (messages.length > 0) {
      try {
        localStorage.setItem(STORAGE_KEYS.messages, JSON.stringify(messages.map(withoutPictures)));
      } catch (error) {
        console.error('[Chat] Error persisting messages:', error);
      }
    }
  }, [messages]);

  // Sync messages to active conversation
  useEffect(() => {
    if (activeConversationId && messages.length > 0) {
      setConversations(prev => prev.map(conv =>
        conv.id === activeConversationId
          ? { ...conv, messages, updatedAt: new Date() }
          : conv
      ));
    }
  }, [messages, activeConversationId]);

  // Persist conversations when they change
  useEffect(() => {
    if (conversations.length > 0) {
      try {
        localStorage.setItem(STORAGE_KEYS.conversations, JSON.stringify(conversations.map((conv) => ({ ...conv, messages: conv.messages.map(withoutPictures) }))));
      } catch (error) {
        console.error('[Chat] Error persisting conversations:', error);
      }
    }
  }, [conversations]);

  // Persist active conversation ID
  useEffect(() => {
    try {
      if (activeConversationId) {
        localStorage.setItem(STORAGE_KEYS.activeConversation, activeConversationId);
      }
    } catch (error) {
      console.error('[Chat] Error persisting active conversation:', error);
    }
  }, [activeConversationId]);

  // Load messages when conversation is selected from sidebar
  useEffect(() => {
    if (activeConversationId) {
      const conv = conversations.find(c => c.id === activeConversationId);
      if (conv && conv.messages) {
        setMessages(conv.messages.map(endLostCalls));
        if (conv.modelId) {
          setSelectedModel(conv.modelId);
        }
      }
    }
  }, [activeConversationId]); // Only run when activeConversationId changes, not conversations

  // Text and vision models
  const { data: modelsResponse, isLoading: modelsLoading } = useQuery({
    queryKey: ['models', 'chat'],
    queryFn: () => listModels(),
    refetchInterval: 5000,
  });

  const loadedModels = loadedChatModels(modelsResponse?.models);

  // Documents that answers should use
  const opened = (useLocation().state as { collection?: string } | null)?.collection;
  const [chosenCollection, setChosenCollection] = useState(() => opened ?? localStorage.getItem(STORAGE_KEYS.collection) ?? '');
  const collections = useQuery({ queryKey: ['collections'], queryFn: listCollections, retry: false }).data?.collections;
  const usableCollections = (collections ?? []).filter(({ document_count }) => document_count > 0);
  const collection = usableCollections.some(({ id }) => id === chosenCollection) ? chosenCollection : '';
  const chooseCollection = (id: string) => {
    setChosenCollection(id);
    localStorage.setItem(STORAGE_KEYS.collection, id);
  };
  // Tools that the model may suggest
  const availableTools = useQuery({ queryKey: ['tools'], queryFn: listTools, retry: false }).data ?? [];
  const [wantsTools, setWantsTools] = useState(() => localStorage.getItem(STORAGE_KEYS.tools) === 'on');
  const chooseTools = (on: boolean) => {
    setWantsTools(on);
    localStorage.setItem(STORAGE_KEYS.tools, on ? 'on' : 'off');
  };
  const tools = wantsTools && settings.use_streaming ? availableTools.slice(0, MOST_TOOLS) : undefined;
  // Snapshot the server-authoritative loaded ids. A conversation can outlive a
  // model unload/switch performed in another tab, so never route a request with
  // an id that is absent from the latest snapshot.
  const requestModelId = resolveLoadedModelId(selectedModel, loadedModels);

  // A model can be unloaded or switched by another page/process while a chat
  // tab remains open. Never send a stale model id: the server correctly
  // rejects explicit routes for models that are no longer loaded (422).
  useEffect(() => {
    // No answer yet is not "nothing loaded": keep the restored selection.
    if (!modelsResponse) return;
    const loadedIds = new Set(loadedModels.map((model: any) => model.id));
    if (loadedIds.size === 0) {
      if (selectedModel) setSelectedModel('');
      return;
    }
    if (!loadedIds.has(selectedModel)) {
      const nextModel = activeModelId && loadedIds.has(activeModelId)
        ? activeModelId
        : loadedModels[0].id;
      setSelectedModel(nextModel);
    }
  }, [modelsResponse, loadedModels, selectedModel, activeModelId]);

  // Chat mutation
  const chatMutation = useMutation({
    mutationFn: ({ fresh, ...params }: Parameters<typeof sendChatMessage>[0] & { fresh: boolean }) => sendChatMessage(params, fresh),
    onSuccess: (data) => {
      if (nobodyWaits.current) return;
      let rawContent = data.response || data.choices?.[0]?.message?.content || '';

      // Extract thinking/reasoning from the response
      const extracted = extractChainOfThought(rawContent);
      let content = settings.filter_chain_of_thought ? extracted.cleanResponse : rawContent;

      const assistantMessage: Message = {
        id: crypto.randomUUID(),
        role: 'assistant',
        content,
        timestamp: new Date(),
        tokensPerSecond: data.usage?.tokens_per_second,
        totalTokens: data.usage?.total_tokens,
        latencyMs: data.usage?.latency_ms,
        modelId: selectedModel,
        thinking: extracted.thinking,
        reasoning: extracted.reasoning,
        // vPID L2 Context metrics
        cacheHit: data.cache_hit,
        contextTokens: data.usage?.context_tokens,
        speedup: data.saved_reply ? undefined : data.speedup,
        savedReply: data.saved_reply,
        sources: data.sources,
      };

      setMessages(prev => [...prev, assistantMessage]);
    },
    onError: (error: any) => {
      if (nobodyWaits.current) return;
      const errorMessage: Message = {
        id: crypto.randomUUID(),
        role: 'assistant',
        content: `Error: ${error.response?.data?.error?.message || error.message || 'Unknown error'}`,
        timestamp: new Date(),
      };
      putBack();
      setMessages(prev => [...prev, errorMessage]);
    },
  });

  // Toggle thinking expansion for a message
  const toggleThinking = (messageId: string) => {
    setExpandedThinking(prev => {
      const newSet = new Set(prev);
      if (newSet.has(messageId)) {
        newSet.delete(messageId);
      } else {
        newSet.add(messageId);
      }
      return newSet;
    });
  };

  // Stop streaming
  const stopStreaming = useCallback(() => {
    streamingClient.close();
    setIsStreaming(false);

    // Mark as complete to prevent onComplete from also saving
    onCompleteCalledRef.current = true;

    // Use refs for reliable access to current values
    const currentText = streamingTextRef.current;
    const startTime = streamingMetricsRef.current.startTime;
    const tokenCount = streamingMetricsRef.current.tokenCount;

    if (currentText) {
      // Calculate final metrics
      const finalElapsed = startTime > 0 ? Date.now() - startTime : 0;
      const finalTps = finalElapsed > 0 ? (tokenCount / (finalElapsed / 1000)) : 0;

      const extracted = extractChainOfThought(currentText);
      const content = settings.filter_chain_of_thought ? extracted.cleanResponse : currentText;
      const assistantMessage: Message = {
        id: crypto.randomUUID(),
        role: 'assistant',
        content,
        timestamp: new Date(),
        modelId: selectedModel,
        thinking: extracted.thinking,
        reasoning: extracted.reasoning,
        // Include metrics even when stopped early
        tokensPerSecond: finalTps,
        totalTokens: tokenCount,
        latencyMs: finalElapsed,
        sources: streamingSourcesRef.current,
      };
      setMessages(prev => [...prev, assistantMessage]);
    } else {
      putBack();
    }

    // Clear all streaming state
    setStreamingText('');
    streamingTextRef.current = '';
    streamingMetricsRef.current = { startTime: 0, tokenCount: 0 };
    setStreamingMetrics({ startTime: 0, tokenCount: 0, tokensPerSecond: 0 });
  }, [streamingClient, settings.filter_chain_of_thought, selectedModel, putBack]);

  /** Before another conversation is opened: an answer that is still being written stays with its own */
  const leaveConversation = () => {
    flushSync(() => {
      if (isStreaming) stopStreaming();
      if (chatMutation.isPending) {
        nobodyWaits.current = true;
        putBack();
      }
    });
  };

  // Auto-scroll to bottom
  useEffect(() => {
    messagesEndRef.current?.scrollIntoView({ behavior: 'smooth' });
  }, [messages]);

  // Sync selected model with store or auto-select first available model
  useEffect(() => {
    if (activeModelId && !selectedModel) {
      setSelectedModel(activeModelId);
    } else if (!selectedModel && loadedModels.length > 0) {
      // Auto-select first loaded model if none selected
      const firstModel = loadedModels[0];
      setSelectedModel(firstModel.id);
    }
  }, [activeModelId, selectedModel, loadedModels]);

  /** Sends `text` after the `earlier` messages. The answer takes the place of `replaced`. */
  const send = (text: string, before: Message[], replaced: Message[], added: string[] = [], lost = 0) => {
    if ((!text.trim() && added.length === 0) || !requestModelId) return;
    const earlier = before.map(denyOpenCalls);
    const again = replaced.length > 0;
    replacedRef.current = replaced;

    const userMessage: Message = {
      id: crypto.randomUUID(),
      role: 'user',
      content: text,
      timestamp: new Date(),
      ...(added.length > 0 && { pictures: added }),
      ...(lost > 0 && { lostPictures: lost }),
    };
    if (added.length > 0) keepPictures(userMessage.id, added);

    // Create a new conversation if one doesn't exist
    let currentConvId = activeConversationId;
    if (!currentConvId) {
      const newConvId = crypto.randomUUID();
      const title = text.length > 50 ? text.slice(0, 50) + '...' : text.trim() || 'Picture';
      const newConv: Conversation = {
        id: newConvId,
        title,
        messages: [userMessage],
        modelId: requestModelId,
        createdAt: new Date(),
        updatedAt: new Date(),
        starred: false,
      };
      setConversations(prev => [newConv, ...prev]);
      setActiveConversationId(newConvId);
      currentConvId = newConvId;
    } else {
      // Update existing conversation with new message
      setConversations(prev => prev.map(conv =>
        conv.id === currentConvId
          ? { ...conv, messages: [...earlier, userMessage], updatedAt: new Date() }
          : conv
      ));
    }

    setMessages([...earlier, userMessage]);
    if (!again) {
      setInput('');
      setPictures([]);
    }
    answer([...earlier, userMessage], again);
  };

  /** Asks the model to go on after these messages. */
  const answer = (history: Message[], again: boolean) => {
    // Limit context to prevent OOM - keep last N messages and truncate long content
    const MAX_CONTEXT_MESSAGES = 10; // Keep last 10 messages (5 turns)
    const MAX_MESSAGE_LENGTH = 1500; // Truncate messages longer than 1500 chars

    const recentMessages = history.slice(-MAX_CONTEXT_MESSAGES);
    const chatMessages = recentMessages.map(m => ({
      role: m.role,
      content: m.content.length > MAX_MESSAGE_LENGTH
        ? m.content.slice(0, MAX_MESSAGE_LENGTH) + '...'
        : m.content,
    }));

    // Build ISON tabular context for older messages (proper ISON v1.0 format)
    // Format: table.context with turn/role/content fields
    const buildISONContext = (msgs: typeof chatMessages) => {
      if (msgs.length <= 2) return null; // No context needed for first turn

      const contextMsgs = msgs.slice(0, -1); // All except current message

      // ISON string serializer (follows ISON v1.0 spec)
      const serializeString = (s: string): string => {
        // Compress whitespace: newlines and multiple spaces become single space
        s = s.replace(/\s+/g, ' ').trim();

        // Check if quoting is needed per ISON spec
        const needsQuotes =
          s.includes(' ') ||
          s.includes('\t') ||
          s.includes('"') ||
          s.includes('\\') ||
          s === 'true' ||
          s === 'false' ||
          s === 'null' ||
          s.startsWith(':') ||
          /^-?\d+(\.\d+)?$/.test(s);

        if (!needsQuotes) return s;

        // Escape and quote
        const escaped = s
          .replace(/\\/g, '\\\\')
          .replace(/"/g, '\\"')
          .replace(/\n/g, '\\n')
          .replace(/\t/g, '\\t');

        return `"${escaped}"`;
      };

      let turnNum = 1;
      const rows: string[] = [
        '# Conversation history',
        'table.context',
        'turn role content'
      ];

      for (let i = 0; i < contextMsgs.length; i++) {
        const m = contextMsgs[i];
        const role = m.role === 'user' ? 'U' : 'A';
        const content = serializeString(m.content);
        rows.push(`${turnNum} ${role} ${content}`);
        if (m.role === 'assistant') turnNum++;
      }

      return rows.join('\n');
    };

    // Use streaming if enabled
    if (settings.use_streaming || history.some((message) => message.toolCalls)) {
      setIsStreaming(true);
      setStreamingText('');

      // Initialize streaming metrics and refs for reliable access in callbacks
      const streamStartTime = Date.now();
      let cacheHit: boolean | undefined;
      let savedReply: boolean | undefined;
      streamingSourcesRef.current = undefined;
      streamingCallsRef.current = [];
      streamingTextRef.current = '';
      streamingMetricsRef.current = { startTime: streamStartTime, tokenCount: 0 };
      onCompleteCalledRef.current = false;  // Reset guard for new stream
      setStreamingMetrics({ startTime: streamStartTime, tokenCount: 0, tokensPerSecond: 0 });

      // Capture model at start (won't change during stream)
      const streamModelId = requestModelId;
      const filterCoT = settings.filter_chain_of_thought;

      // Build prompt based on model type - each model family has its own chat template
      const modelLower = requestModelId.toLowerCase();
      const isonContext = buildISONContext(chatMessages);
      const currentMessage = chatMessages[chatMessages.length - 1];
      const userMsg = currentMessage.content;
      const sysPrompt = isonContext || settings.system_prompt;

      // Detect model family from name
      const isGemma = modelLower.includes('gemma');
      const isLlama3 = modelLower.includes('llama') && (modelLower.includes('3') || modelLower.includes('3.'));
      const isLlama2 = modelLower.includes('llama') && !isLlama3;
      const isMistral = modelLower.includes('mistral') || modelLower.includes('mixtral');
      const isQwen = modelLower.includes('qwen');
      const isPhi = modelLower.includes('phi');
      const isDeepSeek = modelLower.includes('deepseek');
      const isTinyLlama = modelLower.includes('tinyllama');
      const isOpenChat = modelLower.includes('openchat');
      const isVicuna = modelLower.includes('vicuna');
      const isZephyr = modelLower.includes('zephyr');
      const isOrcaMini = modelLower.includes('orca');
      const isChatML = isQwen || isDeepSeek || modelLower.includes('yi-') || modelLower.includes('internlm');
      const isGPTOSS = modelLower.includes('gpt-oss') || modelLower.includes('gptoss');

      let prompt: string;

      if (isGemma) {
        // Gemma format
        prompt = sysPrompt
          ? `<start_of_turn>system\n${sysPrompt}<end_of_turn>\n<start_of_turn>user\n${userMsg}<end_of_turn>\n<start_of_turn>model\n`
          : `<start_of_turn>user\n${userMsg}<end_of_turn>\n<start_of_turn>model\n`;
      } else if (isLlama3) {
        // Llama 3 format
        prompt = sysPrompt
          ? `<|begin_of_text|><|start_header_id|>system<|end_header_id|>\n\n${sysPrompt}<|eot_id|><|start_header_id|>user<|end_header_id|>\n\n${userMsg}<|eot_id|><|start_header_id|>assistant<|end_header_id|>\n\n`
          : `<|begin_of_text|><|start_header_id|>user<|end_header_id|>\n\n${userMsg}<|eot_id|><|start_header_id|>assistant<|end_header_id|>\n\n`;
      } else if (isMistral) {
        // Mistral/Mixtral format
        prompt = sysPrompt
          ? `<s>[INST] ${sysPrompt}\n\n${userMsg} [/INST]`
          : `<s>[INST] ${userMsg} [/INST]`;
      } else if (isChatML || isGPTOSS) {
        // ChatML format (Qwen, DeepSeek, Yi, InternLM, GPT-OSS)
        prompt = sysPrompt
          ? `<|im_start|>system\n${sysPrompt}<|im_end|>\n<|im_start|>user\n${userMsg}<|im_end|>\n<|im_start|>assistant\n`
          : `<|im_start|>user\n${userMsg}<|im_end|>\n<|im_start|>assistant\n`;
      } else if (isPhi) {
        // Phi format
        prompt = sysPrompt
          ? `<|system|>\n${sysPrompt}<|end|>\n<|user|>\n${userMsg}<|end|>\n<|assistant|>\n`
          : `<|user|>\n${userMsg}<|end|>\n<|assistant|>\n`;
      } else if (isTinyLlama || isZephyr) {
        // TinyLlama/Zephyr format
        prompt = sysPrompt
          ? `<|system|>\n${sysPrompt}</s>\n<|user|>\n${userMsg}</s>\n<|assistant|>\n`
          : `<|user|>\n${userMsg}</s>\n<|assistant|>\n`;
      } else if (isOpenChat) {
        // OpenChat format
        prompt = sysPrompt
          ? `GPT4 Correct System: ${sysPrompt}<|end_of_turn|>GPT4 Correct User: ${userMsg}<|end_of_turn|>GPT4 Correct Assistant:`
          : `GPT4 Correct User: ${userMsg}<|end_of_turn|>GPT4 Correct Assistant:`;
      } else if (isVicuna || isLlama2) {
        // Vicuna/Llama2 format
        prompt = sysPrompt
          ? `${sysPrompt}\n\nUSER: ${userMsg}\nASSISTANT:`
          : `USER: ${userMsg}\nASSISTANT:`;
      } else if (isOrcaMini) {
        // Orca Mini format
        prompt = sysPrompt
          ? `### System:\n${sysPrompt}\n\n### User:\n${userMsg}\n\n### Assistant:\n`
          : `### User:\n${userMsg}\n\n### Assistant:\n`;
      } else {
        // Generic/Alpaca format (fallback)
        prompt = sysPrompt
          ? `### System:\n${sysPrompt}\n\n### Human:\n${userMsg}\n\n### Assistant:\n`
          : `### Human:\n${userMsg}\n\n### Assistant:\n`;
      }

      console.log('[Chat] Using template for model:', modelLower.substring(0, 20), '→',
        isGemma ? 'Gemma' : isLlama3 ? 'Llama3' : isMistral ? 'Mistral' :
        isChatML ? 'ChatML' : isPhi ? 'Phi' : isTinyLlama ? 'TinyLlama' :
        isOpenChat ? 'OpenChat' : isVicuna ? 'Vicuna' : isOrcaMini ? 'Orca' : 'Generic');

      // Build messages array for context caching (server needs this for vPID L2)
      // The server keeps the conversation loaded and shortens long ones itself.
      // Trimming here would change earlier messages and force a full re-read.
      const MAX_STREAM_MESSAGES = 200; // The server accepts 256
      const streamMessages = messagesForModel(history, MAX_STREAM_MESSAGES);

      // Add system prompt if set
      if (settings.system_prompt) {
        streamMessages.unshift({ role: 'system' as const, content: settings.system_prompt });
      }

      console.log('[Chat] Sending', streamMessages.length, 'messages for context caching');

      streamingClient.connect(
        {
          messages: streamMessages,  // Send full history for vPID L2 context caching
          max_tokens: settings.max_tokens,
          model: requestModelId,
          temperature: settings.temperature,
          top_p: settings.top_p,
          top_k: settings.top_k,
          repeat_penalty: settings.repeat_penalty,
          presence_penalty: settings.presence_penalty,
          frequency_penalty: settings.frequency_penalty,
          seed: settings.seed === -1 ? undefined : settings.seed,
          enable_thinking: settings.enable_extended_thinking,
          thinking_budget_tokens: settings.thinking_budget_tokens,
          use_context_cache: settings.use_context_cache,
          collection,
          tools,
          fresh: again,
        },
        (token: StreamToken) => {
          // Append to the ref here, not inside a state updater: React may defer
          // updaters until after onComplete, which would then see no text and
          // drop a reply that arrived in one burst.
          streamingTextRef.current += token.token;
          cacheHit = token.cache_hit;
          savedReply = token.saved_reply;
          const rawText = streamingTextRef.current;
          // Keep reasoning out of the live transcript when filtering is enabled.
          // The raw buffer remains intact so the final response can still retain
          // reasoning metadata when the user explicitly enables it.
          setStreamingText(filterCoT ? filterChainOfThought(rawText) : rawText);

          // Update metrics (both state and ref)
          // Speed is measured from the first token, without the wait before it
          if (streamingMetricsRef.current.tokenCount === 0) {
            streamingMetricsRef.current.startTime = Date.now();
          }
          streamingMetricsRef.current.tokenCount++;
          const elapsed = (Date.now() - streamingMetricsRef.current.startTime) / 1000;
          const tps = elapsed > 0 ? streamingMetricsRef.current.tokenCount / elapsed : 0;
          setStreamingMetrics({
            startTime: streamStartTime,
            tokenCount: streamingMetricsRef.current.tokenCount,
            tokensPerSecond: tps,
          });
        },
        (error: Error) => {
          console.error('[Chat] Streaming error:', error);
          setIsStreaming(false);
          streamingTextRef.current = '';
          streamingMetricsRef.current = { startTime: 0, tokenCount: 0 };
          setStreamingMetrics({ startTime: 0, tokenCount: 0, tokensPerSecond: 0 });
          const errorMessage: Message = {
            id: crypto.randomUUID(),
            role: 'assistant',
            content: `Streaming error: ${error.message}`,
            timestamp: new Date(),
          };
          putBack();
          setMessages(prev => [...prev, errorMessage]);
        },
        () => {
          // Guard against double onComplete calls
          if (onCompleteCalledRef.current) {
            console.warn('[Chat] onComplete called multiple times - ignoring duplicate');
            return;
          }
          onCompleteCalledRef.current = true;

          // Get current values from refs (not stale closures)
          const currentText = streamingTextRef.current;
          const tokenCount = streamingMetricsRef.current.tokenCount;
          const finalElapsed = Date.now() - streamStartTime;
          const generationMs = Date.now() - streamingMetricsRef.current.startTime;
          const finalTps = tokenCount > 0 && generationMs > 0 ? (tokenCount / (generationMs / 1000)) : 0;

          console.log('[Chat] Streaming complete:', {
            textLength: currentText.length,
            tokenCount,
            elapsedMs: finalElapsed,
            tps: finalTps.toFixed(1),
          });

          setIsStreaming(false);

          // Save message using ref value (guaranteed to be current)
          if (currentText || streamingCallsRef.current.length > 0) {
            try {
              const extracted = extractChainOfThought(currentText);
              const content = filterCoT ? extracted.cleanResponse : currentText;
              const assistantMessage: Message = {
                id: crypto.randomUUID(),
                role: 'assistant',
                content,
                timestamp: new Date(),
                modelId: streamModelId,
                thinking: extracted.thinking,
                reasoning: extracted.reasoning,
                tokensPerSecond: savedReply ? undefined : finalTps,
                totalTokens: tokenCount,
                latencyMs: finalElapsed,
                cacheHit,
                savedReply,
                sources: streamingSourcesRef.current,
                ...(streamingCallsRef.current.length > 0 && { toolCalls: streamingCallsRef.current }),
              };
              setMessages(prev => [...prev, assistantMessage]);
              console.log('[Chat] Message saved successfully');
            } catch (error) {
              console.error('[Chat] Error saving message:', error);
              // Still show the response even if processing failed
              const fallbackMessage: Message = {
                id: crypto.randomUUID(),
                role: 'assistant',
                content: currentText,
                timestamp: new Date(),
                modelId: streamModelId,
                tokensPerSecond: savedReply ? undefined : finalTps,
                totalTokens: tokenCount,
                latencyMs: finalElapsed,
                cacheHit,
                savedReply,
              };
              setMessages(prev => [...prev, fallbackMessage]);
            }
          } else {
            console.warn('[Chat] onComplete called with empty text');
            putBack();
          }

          // Clear streaming state
          setStreamingText('');
          streamingTextRef.current = '';
          streamingMetricsRef.current = { startTime: 0, tokenCount: 0 };
          setStreamingMetrics({ startTime: 0, tokenCount: 0, tokensPerSecond: 0 });
        },
        (sources) => { streamingSourcesRef.current = sources; },
        (parts) => { streamingCallsRef.current = addCallParts(streamingCallsRef.current, parts); },
      );
    } else {
      // Use regular mutation with ISON context
      const isonContext = buildISONContext(chatMessages);
      const currentMessage = chatMessages[chatMessages.length - 1];

      // Build messages array with ISON context as system message
      const apiMessages = recentMessages.some(m => m.pictures?.length)
        ? messagesWithPictures(recentMessages)
        : isonContext
        ? [
            { role: 'system' as const, content: `${isonContext}\n\nRespond to the user's latest message based on the conversation history above.` },
            currentMessage,
          ]
        : chatMessages;

      nobodyWaits.current = false;
      chatMutation.mutate({
        fresh: again,
        model: requestModelId,
        messages: apiMessages,
        max_tokens: settings.max_tokens,
        temperature: settings.temperature,
        top_p: settings.top_p,
        top_k: settings.top_k,
        repeat_penalty: settings.repeat_penalty,
        presence_penalty: settings.presence_penalty,
        frequency_penalty: settings.frequency_penalty,
        seed: settings.seed === -1 ? undefined : settings.seed,
        chat_template_kwargs: { enable_thinking: settings.enable_extended_thinking },
        ...(collection && { collection }),
        // Extended thinking configuration (Anthropic-style)
        ...(settings.enable_extended_thinking && {
          thinking: {
            type: 'enabled',
            budget_tokens: settings.thinking_budget_tokens,
          },
        }),
      });
    }
  };

  // Decisions about tools. Results arrive later, so they need the messages of that time
  const latestMessages = useRef(messages);
  latestMessages.current = messages;
  const onPage = useRef(true);
  useEffect(() => { onPage.current = true; return () => { onPage.current = false; }; }, []);
  const answerRef = useRef(answer);
  answerRef.current = answer;
  const changeCall = (messageId: string, callId: string, change: Partial<ToolCall>) => {
    const next = latestMessages.current.map((message) => (message.id === messageId
      ? { ...message, toolCalls: message.toolCalls?.map((call) => (call.id === callId ? { ...call, ...change } : call)) } : message));
    latestMessages.current = next;
    setMessages(next);
    const last = next[next.length - 1];
    // The model goes on when it has all results
    if (change.state !== 'running' && last?.id === messageId && last.toolCalls?.every(isSettled) && onPage.current) {
      replacedRef.current = [];  // The new answer is there, and a tool may have run for it
      answerRef.current(next, false);
    }
  };
  const allowCall = async (messageId: string, call: ToolCall) => {
    const input = readArguments(call.arguments);
    if (!input) return;
    changeCall(messageId, call.id, { state: 'running' });
    try {
      const result = await callTool(call.name, input);
      changeCall(messageId, call.id, { state: result.is_error ? 'failed' : 'done', result: resultText(result) });
    } catch (error) {
      changeCall(messageId, call.id, { state: 'failed', result: handleApiError(error) });
    }
  };
  // Pictures for the next message
  const [pictures, setPictures] = useState(draft.pictures);
  useEffect(() => { draft.pictures = pictures; }, [pictures]);
  const [reading, setReading] = useState(0);
  const [pictureProblem, setPictureProblem] = useState<string | null>(null);
  const pictureInput = useRef<HTMLInputElement>(null);
  const addPictures = async (files: File[]) => {
    setPictureProblem(null);
    setReading((count) => count + 1);
    const read = await Promise.allSettled(files.map(readPicture));
    setReading((count) => count - 1);
    const usable = read.flatMap((result) => (result.status === 'fulfilled' ? [result.value] : []));
    const room = MOST_IN_MESSAGE - pictures.length;
    if (usable.length < files.length) setPictureProblem('This file cannot be used. Choose PNG, JPEG or WebP pictures.');
    else if (usable.length > room) setPictureProblem(`A message can have at most ${MOST_IN_MESSAGE} pictures.`);
    setPictures((all) => [...all, ...usable].slice(0, MOST_IN_MESSAGE));
  };
  const chatModel = loadedModels.find((model) => model.id === requestModelId);
  const seeing = loadedModels.find((model) => model.type === 'vision');
  // Earlier pictures are sent again with each message
  const cannotSee = Boolean(chatModel) && !maySeePictures(chatModel) && (pictures.length > 0 || messages.some((message) => message.pictures?.length));
  const canSend = (input.trim() !== '' || pictures.length > 0) && requestModelId !== '' && !cannotSee && reading === 0 && !chatMutation.isPending;
  const handleSend = () => { if (canSend) send(input, messages, [], pictures); };

  // Handle key press
  const handleKeyPress = (e: React.KeyboardEvent) => {
    if (e.key === 'Enter' && !e.shiftKey) {
      e.preventDefault();
      handleSend();
    }
  };

  // Copy message
  const copyMessage = (message: Message) => {
    navigator.clipboard.writeText(message.content);
    setCopiedMessageId(message.id);
    setTimeout(() => setCopiedMessageId(null), 2000);
  };

  // Load preset
  const loadPreset = (presetKey: string) => {
    const preset = PRESETS[presetKey as keyof typeof PRESETS];
    if (preset) {
      setSettings(prev => ({ ...prev, ...preset.settings }));
      setActivePreset(presetKey);
    }
  };

  // New conversation / Clear chat
  const newConversation = () => {
    leaveConversation();
    setMessages([]);
    setPictures([]);
    setActiveConversationId(null);
    // Clear persisted messages
    try {
      localStorage.removeItem(STORAGE_KEYS.messages);
      localStorage.removeItem(STORAGE_KEYS.activeConversation);
    } catch (error) {
      console.error('[Chat] Error clearing persisted data:', error);
    }
    inputRef.current?.focus();
  };

  // Handle feedback (thumbs up/down)
  const handleFeedback = (messageId: string, feedback: 'positive' | 'negative') => {
    setMessages(prev => prev.map(msg =>
      msg.id === messageId
        ? { ...msg, feedback: msg.feedback === feedback ? null : feedback }
        : msg
    ));
  };

  // Regenerate response
  const handleRegenerate = (messageId: string) => {
    const messageIndex = messages.findIndex(m => m.id === messageId);
    if (messageIndex === -1) return;

    // Find the user message that triggered this response
    let userMessageIndex = -1;
    for (let index = messageIndex - 1; index >= 0; index -= 1) {
      if (messages[index].role === 'user') {
        userMessageIndex = index;
        break;
      }
    }
    if (userMessageIndex === -1) return;

    const { content, pictures: shown, lostPictures } = messages[userMessageIndex];
    if (lostPictures && !shown?.length && !content.trim()) return;
    send(content, messages.slice(0, userMessageIndex), messages.slice(userMessageIndex), shown, lostPictures);
  };


  // Get active model info
  const activeModel = loadedModels.find((m: any) => m.id === selectedModel);

  return (
    <div className="flex h-[calc(100vh-4rem)] overflow-hidden -m-3 md:-m-6">
      <h1 className="sr-only">Chat</h1>
      {/* Conversation History Sidebar */}
      <AnimatePresence>
        {showHistory && (
          <motion.div
            initial={{ width: 0, opacity: 0 }}
            animate={{ width: 280, opacity: 1 }}
            exit={{ width: 0, opacity: 0 }}
            className="border-r border-surface-200 dark:border-surface-800 bg-surface-50 dark:bg-surface-900 overflow-hidden"
          >
            <div className="h-full flex flex-col">
              {/* Header */}
              <div className="p-4 border-b border-surface-200 dark:border-surface-800">
                <Button
                  variant="primary"
                  className="w-full"
                  onClick={newConversation}
                >
                  <Plus className="w-4 h-4" />
                  New Chat
                </Button>
              </div>

              {/* Conversations List */}
              <div className="flex-1 overflow-y-auto p-2 space-y-1">
                {conversations.length === 0 ? (
                  <div className="text-center py-8 text-surface-500">
                    <MessageSquare className="w-8 h-8 mx-auto mb-2 opacity-50" />
                    <p className="text-sm">No conversations yet</p>
                  </div>
                ) : (
                  conversations.map(conv => (
                    <button
                      key={conv.id}
                      onClick={() => {
                        if (conv.id === activeConversationId) return;
                        leaveConversation();
                        setActiveConversationId(conv.id);
                      }}
                      className={clsx(
                        'w-full flex items-center gap-3 px-3 py-2.5 rounded-lg text-left transition-colors',
                        activeConversationId === conv.id
                          ? 'bg-brand-50 dark:bg-brand-900/20 text-brand-700 dark:text-brand-300'
                          : 'hover:bg-surface-100 dark:hover:bg-surface-800'
                      )}
                    >
                      <MessageSquare className="w-4 h-4 flex-shrink-0" />
                      <div className="flex-1 min-w-0">
                        <p className="text-sm font-medium truncate">{conv.title}</p>
                        <p className="text-xs text-surface-500 truncate">
                          {conv.messages.length} messages
                        </p>
                      </div>
                      {conv.starred && <Star className="w-3.5 h-3.5 text-warning-500 fill-warning-500" />}
                    </button>
                  ))
                )}
              </div>
            </div>
          </motion.div>
        )}
      </AnimatePresence>

      {/* Main Chat Area */}
      <div className="flex-1 flex flex-col min-w-0">
        {/* Chat Header */}
        <div className="flex items-center justify-between gap-2 px-3 sm:px-6 py-3 border-b border-surface-200 dark:border-surface-800 bg-white dark:bg-surface-900">
          <div className="flex items-center gap-2 sm:gap-4 min-w-0">
            <IconButton
              icon={showHistory ? <PanelRightClose /> : <PanelRightOpen />}
              label="Toggle history"
              onClick={() => setShowHistory(!showHistory)}
            />

            {/* Model Selector */}
            <div className="relative min-w-0">
              <select
                value={selectedModel}
                onChange={(e) => {
                  setSelectedModel(e.target.value);
                }}
                aria-label="Model"
                disabled={modelsLoading || loadedModels.length === 0}
                className="appearance-none pl-10 pr-8 py-2 rounded-xl bg-surface-100 dark:bg-surface-800 border border-surface-200 dark:border-surface-700 text-sm font-medium focus:outline-none focus:ring-2 focus:ring-brand-500 w-full sm:min-w-[200px]"
              >
                <option value="">Select model...</option>
                {loadedModels.map((model: any) => (
                  <option key={model.id} value={model.id}>
                    {model.name}
                  </option>
                ))}
              </select>
              <Cpu className="absolute left-3 top-1/2 -translate-y-1/2 w-4 h-4 text-surface-400" />
              <ChevronDown className="absolute right-3 top-1/2 -translate-y-1/2 w-4 h-4 text-surface-400" />
            </div>

            {activeModel && (
              <div className="hidden sm:flex items-center gap-2">
                <Badge variant="success" dot>Ready</Badge>
                <span className="text-xs text-surface-500">{speed(activeModel.throughput_toks)}</span>
              </div>
            )}
          </div>

          <div className="flex items-center gap-2">
            {messages.length > 0 && (
              <Button variant="ghost" size="sm" onClick={newConversation}>
                <Plus className="w-4 h-4 mr-1.5" />
                New chat
              </Button>
            )}
            <IconButton
              icon={<Settings2 className={clsx(showSettings && 'text-brand-500')} />}
              label="Settings"
              onClick={() => setShowSettings(!showSettings)}
            />
          </div>
        </div>

        {/* Messages Container */}
        {/* The text itself changes too often to be read out while it is written */}
        <p role="status" className="sr-only">
          {chatMutation.isPending || isStreaming ? 'Writing an answer' : messages[messages.length - 1]?.role === 'assistant' ? 'The answer is complete' : ''}
        </p>
        <div className="flex-1 overflow-y-auto">
          {messages.length === 0 && modelsResponse && loadedModels.length === 0 ? (
            <div className="min-h-full flex items-center p-6"><FirstModel /></div>
          ) : messages.length === 0 ? (
            // Welcome Screen
            <div className="h-full flex flex-col items-center justify-center p-8">
              <div className="w-20 h-20 rounded-2xl bg-gradient-to-br from-brand-500 to-ai-purple flex items-center justify-center mb-6">
                <Sparkles className="w-10 h-10 text-white" />
              </div>
              <h2 className="text-2xl font-bold text-surface-900 dark:text-white mb-2">
                Start a Conversation
              </h2>
              <p className="text-surface-500 text-center max-w-md mb-8">
                Select a model and send a message to begin. Your conversation will appear here.
              </p>

              {/* Quick Prompts */}
              <div className="grid grid-cols-2 gap-3 max-w-xl w-full">
                {[
                  { icon: Code2, text: 'Help me write code', prompt: 'Help me write a function that...' },
                  { icon: FileText, text: 'Explain a concept', prompt: 'Explain the concept of...' },
                  { icon: Brain, text: 'Brainstorm ideas', prompt: 'Help me brainstorm ideas for...' },
                  { icon: Wand2, text: 'Creative writing', prompt: 'Write a creative story about...' },
                ].map((item, i) => (
                  <button
                    key={i}
                    onClick={() => setInput(item.prompt)}
                    className="flex items-center gap-3 p-4 rounded-xl border border-surface-200 dark:border-surface-700 hover:border-brand-500 dark:hover:border-brand-500 hover:bg-brand-50 dark:hover:bg-brand-900/10 transition-all text-left group"
                  >
                    <div className="w-10 h-10 rounded-lg bg-surface-100 dark:bg-surface-800 group-hover:bg-brand-100 dark:group-hover:bg-brand-900/30 flex items-center justify-center transition-colors">
                      <item.icon className="w-5 h-5 text-surface-500 group-hover:text-brand-600" />
                    </div>
                    <span className="text-sm font-medium text-surface-700 dark:text-surface-300">
                      {item.text}
                    </span>
                  </button>
                ))}
              </div>
            </div>
          ) : (
            // Messages List
            <div className="max-w-4xl mx-auto py-6 px-4 space-y-6">
              {messages.map((message) => (
                <motion.div
                  key={message.id}
                  data-testid={`chat-message-${message.role}`}
                  initial={{ opacity: 0, y: 10 }}
                  animate={{ opacity: 1, y: 0 }}
                  className={clsx(
                    'group flex gap-4',
                    message.role === 'user' ? 'flex-row-reverse' : ''
                  )}
                >
                  {/* Avatar */}
                  <div className={clsx(
                    'w-9 h-9 rounded-xl flex items-center justify-center flex-shrink-0',
                    message.role === 'user'
                      ? 'bg-gradient-to-br from-surface-700 to-surface-900'
                      : 'bg-gradient-to-br from-brand-500 to-ai-purple'
                  )}>
                    {message.role === 'user'
                      ? <User className="w-5 h-5 text-white" />
                      : <Bot className="w-5 h-5 text-white" />
                    }
                  </div>

                  {/* Message Content */}
                  <div className={clsx(
                    'flex-1 max-w-[85%]',
                    message.role === 'user' ? 'text-right' : ''
                  )}>
                    {/* Extended Thinking Section (for assistant messages with thinking) */}
                    {message.role === 'assistant' && message.thinking && (
                      <div className="mb-2">
                        <button
                          onClick={() => toggleThinking(message.id)}
                          className="flex items-center gap-2 px-3 py-1.5 rounded-lg bg-amber-50 dark:bg-amber-900/20 text-amber-700 dark:text-amber-300 text-sm font-medium hover:bg-amber-100 dark:hover:bg-amber-900/30 transition-colors"
                        >
                          <Lightbulb className="w-4 h-4" />
                          <span>Extended Thinking</span>
                          {expandedThinking.has(message.id) ? (
                            <ChevronUp className="w-4 h-4" />
                          ) : (
                            <ChevronDown className="w-4 h-4" />
                          )}
                        </button>
                        <AnimatePresence>
                          {expandedThinking.has(message.id) && (
                            <motion.div
                              initial={{ height: 0, opacity: 0 }}
                              animate={{ height: 'auto', opacity: 1 }}
                              exit={{ height: 0, opacity: 0 }}
                              className="overflow-hidden"
                            >
                              <div className="mt-2 p-3 rounded-lg bg-amber-50 dark:bg-amber-900/10 border border-amber-200 dark:border-amber-800 text-sm text-surface-700 dark:text-surface-300">
                                <div className="flex items-center gap-2 mb-2 text-amber-600 dark:text-amber-400 font-medium">
                                  <Brain className="w-4 h-4" />
                                  <span>Model's Reasoning Process</span>
                                </div>
                                <pre className="whitespace-pre-wrap font-mono text-xs leading-relaxed">
                                  {message.thinking}
                                </pre>
                              </div>
                            </motion.div>
                          )}
                        </AnimatePresence>
                      </div>
                    )}

                    {(message.content || !message.toolCalls) && <div className={clsx(
                      'inline-block rounded-2xl px-4 py-3 max-w-full overflow-hidden',
                      message.role === 'user'
                        ? 'bg-brand-600 text-white rounded-tr-md'
                        : 'bg-surface-100 dark:bg-surface-800 text-surface-900 dark:text-surface-100 rounded-tl-md'
                    )}>
                      {message.role === 'user' ? (
                        <>
                          {message.pictures && (
                            <div className="flex flex-wrap justify-end gap-2 mb-2">
                              {message.pictures.map((url, i) => (
                                <img key={i} src={url} alt={`Picture ${i + 1} of this message`} className="max-h-64 max-w-full rounded-lg" />
                              ))}
                            </div>
                          )}
                          {!!message.lostPictures && (
                            <p className="text-sm italic">
                              {message.lostPictures === 1 ? 'A picture was here. Pictures are' : `${message.lostPictures} pictures were here. They are`} only kept until the page is closed.
                            </p>
                          )}
                          <p className="whitespace-pre-wrap text-[15px] leading-relaxed">{message.content}</p>
                        </>
                      ) : (
                        <MarkdownRenderer
                          content={message.content}
                          className="text-[15px]"
                        />
                      )}
                    </div>}
                    {message.toolCalls && (
                      <ToolCalls
                        calls={message.toolCalls}
                        disabled={isStreaming || chatMutation.isPending || message.id !== messages[messages.length - 1].id}
                        onAllow={(call) => void allowCall(message.id, call)}
                        onDeny={(call) => changeCall(message.id, call.id, { state: 'denied' })}
                      />
                    )}

                    {message.role === 'assistant' && message.sources && message.sources.length > 0 && (
                      <AnswerPassages answer={message.content} passages={message.sources} />
                    )}

                    {/* Message Meta */}
                    <div className={clsx(
                      'flex flex-wrap items-center gap-x-3 gap-y-1 mt-1.5 text-xs text-surface-500',
                      message.role === 'user' ? 'justify-end' : ''
                    )}>
                      <span>{message.timestamp.toLocaleTimeString()}</span>
                      {message.role === 'assistant' && !!message.tokensPerSecond && (
                        <span className="flex items-center gap-1">
                          <Zap className="w-3 h-3" />
                          {speed(message.tokensPerSecond)}
                        </span>
                      )}
                      {message.role === 'assistant' && !!message.latencyMs && (
                        <span className="flex items-center gap-1">
                          <Clock className="w-3 h-3" />
                          {message.latencyMs}ms
                        </span>
                      )}
                      {/* Chat cache indicator */}
                      {message.role === 'assistant' && message.savedReply && (
                        <span className="flex items-center gap-1 px-1.5 py-0.5 rounded-full text-[10px] font-medium bg-green-100 dark:bg-green-900/30 text-green-700 dark:text-green-400">
                          <Layers className="w-3 h-3" />
                          Saved answer
                        </span>
                      )}
                      {message.role === 'assistant' && !message.savedReply && message.cacheHit !== undefined && (
                        <span className={clsx(
                          'flex items-center gap-1 px-1.5 py-0.5 rounded-full text-[10px] font-medium',
                          message.cacheHit
                            ? 'bg-green-100 dark:bg-green-900/30 text-green-700 dark:text-green-400'
                            : 'bg-gray-100 dark:bg-gray-800 text-gray-600 dark:text-gray-400'
                        )}>
                          <Layers className="w-3 h-3" />
                          {message.cacheHit ? 'Chat cache hit' : 'Not cached'}
                        </span>
                      )}
                      {message.role === 'assistant' && message.speedup && (
                        <span className="flex items-center gap-1 text-green-600 dark:text-green-400 font-medium">
                          <Zap className="w-3 h-3" />
                          {message.speedup}
                        </span>
                      )}

                      {/* Actions */}
                      <div className={clsx(
                        'flex items-center gap-1 opacity-0 group-hover:opacity-100 group-focus-within:opacity-100 transition-opacity',
                        message.role === 'user' ? 'order-first' : ''
                      )}>
                        <button
                          onClick={() => copyMessage(message)} aria-label="Copy"
                          className="p-1 hover:bg-surface-200 dark:hover:bg-surface-700 rounded"
                        >
                          {copiedMessageId === message.id
                            ? <Check className="w-3.5 h-3.5 text-success-500" />
                            : <Copy className="w-3.5 h-3.5" />
                          }
                        </button>
                        {message.role === 'assistant' && (
                          <>
                            <button
                              onClick={() => handleFeedback(message.id, 'positive')} aria-label="Good answer"
                              className={clsx(
                                'p-1 hover:bg-surface-200 dark:hover:bg-surface-700 rounded transition-colors',
                                message.feedback === 'positive' && 'text-success-500 bg-success-100 dark:bg-success-900/30'
                              )}
                            >
                              <ThumbsUp className="w-3.5 h-3.5" />
                            </button>
                            <button
                              onClick={() => handleFeedback(message.id, 'negative')} aria-label="Bad answer"
                              className={clsx(
                                'p-1 hover:bg-surface-200 dark:hover:bg-surface-700 rounded transition-colors',
                                message.feedback === 'negative' && 'text-error-500 bg-error-100 dark:bg-error-900/30'
                              )}
                            >
                              <ThumbsDown className="w-3.5 h-3.5" />
                            </button>
                            {/* Later messages build on an earlier answer */}
                            {message.id === messages[messages.length - 1].id && (
                              <button
                                onClick={() => handleRegenerate(message.id)} aria-label="Answer again"
                                disabled={isStreaming || chatMutation.isPending}
                                className="p-1 hover:bg-surface-200 dark:hover:bg-surface-700 rounded transition-colors"
                                title="Answer again"
                              >
                                <RefreshCw className="w-3.5 h-3.5" />
                              </button>
                            )}
                          </>
                        )}
                      </div>
                    </div>
                  </div>
                </motion.div>
              ))}

              {/* Typing Indicator / Streaming Display */}
              {(chatMutation.isPending || isStreaming) && (
                <motion.div
                  data-testid="chat-streaming-response"
                  initial={{ opacity: 0, y: 10 }}
                  animate={{ opacity: 1, y: 0 }}
                  className="flex gap-4"
                >
                  <div className="w-9 h-9 rounded-xl bg-gradient-to-br from-brand-500 to-ai-purple flex items-center justify-center">
                    <Bot className="w-5 h-5 text-white" />
                  </div>
                  <div className="flex-1 max-w-[85%]">
                    {isStreaming && streamingText ? (
                      <>
                        {/* Streaming indicator with live metrics */}
                        <div className="flex items-center gap-2 mb-2 flex-wrap">
                          <div className="flex items-center gap-1.5 px-2 py-1 rounded-full bg-green-100 dark:bg-green-900/30 text-green-700 dark:text-green-400 text-xs font-medium">
                            <Radio className="w-3 h-3 animate-pulse" />
                            <span>Streaming</span>
                          </div>
                          {/* Live tok/s */}
                          <div className="flex items-center gap-1 px-2 py-1 rounded-full bg-brand-100 dark:bg-brand-900/30 text-brand-700 dark:text-brand-400 text-xs font-medium">
                            <Zap className="w-3 h-3" />
                            <span>{speed(streamingMetrics.tokensPerSecond)}</span>
                          </div>
                          {/* Token count */}
                          <div className="flex items-center gap-1 px-2 py-1 rounded-full bg-surface-100 dark:bg-surface-700 text-surface-600 dark:text-surface-300 text-xs">
                            <span>{streamingMetrics.tokenCount} tokens</span>
                          </div>
                          <button
                            onClick={stopStreaming}
                            className="flex items-center gap-1 px-2 py-1 rounded-full bg-red-100 dark:bg-red-900/30 text-red-700 dark:text-red-400 text-xs font-medium hover:bg-red-200 dark:hover:bg-red-900/50 transition-colors"
                          >
                            <StopCircle className="w-3 h-3" />
                            <span>Stop</span>
                          </button>
                        </div>
                        <div className="bg-surface-100 dark:bg-surface-800 rounded-2xl rounded-tl-md px-4 py-3 max-w-full overflow-hidden">
                          <MarkdownRenderer
                            content={streamingText}
                            className="text-[15px]"
                            isStreaming={true}
                          />
                        </div>
                      </>
                    ) : (
                      <div className="bg-surface-100 dark:bg-surface-800 rounded-2xl rounded-tl-md px-4 py-3">
                        <div className="ai-thinking-dots">
                          <span /><span /><span />
                        </div>
                      </div>
                    )}
                  </div>
                </motion.div>
              )}

              <div ref={messagesEndRef} />
            </div>
          )}
        </div>

        {/* Input Area */}
        <div className="border-t border-surface-200 dark:border-surface-800 bg-white dark:bg-surface-900 p-4">
          <div className="max-w-4xl mx-auto">
            {usableCollections.length > 0 && (
              <div className="flex flex-wrap items-center gap-2 mb-2 text-sm text-surface-600 dark:text-surface-300">
                <FileText className="w-4 h-4" aria-hidden />
                <label htmlFor="chat-documents">Answer from</label>
                <select id="chat-documents" value={collection} onChange={(e) => chooseCollection(e.target.value)}
                  className="max-w-full rounded-lg py-1.5 pl-3 pr-8 text-sm bg-surface-100 dark:bg-surface-800 border border-surface-200 dark:border-surface-700 focus:outline-none focus:ring-2 focus:ring-brand-500">
                  <option value="">no documents</option>
                  {usableCollections.map(({ id, name }) => <option key={id} value={id}>{name}</option>)}
                </select>
              </div>
            )}
            {availableTools.length > 0 && (
              <div className="mb-2 text-sm text-surface-600 dark:text-surface-300">
                <Toggle
                  size="sm"
                  checked={wantsTools && settings.use_streaming}
                  onChange={chooseTools}
                  disabled={!settings.use_streaming}
                  label={availableTools.length === 1 ? 'Use 1 tool' : availableTools.length > MOST_TOOLS ? `Use ${MOST_TOOLS} of ${availableTools.length} tools` : `Use ${availableTools.length} tools`}
                  description={settings.use_streaming ? 'The model can suggest them. Nothing runs before you allow it.' : 'Switch on streaming in the settings to use tools.'}
                />
                {availableTools.length > MOST_TOOLS && (
                  <p className="mt-1">A message can have {MOST_TOOLS} tools, so the model does not know the others. An admin can allow fewer of them.</p>
                )}
              </div>
            )}
            {pictures.length > 0 && (
              <ul className="flex flex-wrap gap-2 mb-2" aria-label="Pictures to send">
                {pictures.map((url, i) => (
                  <li key={`${i}-${url.length}`} className="relative">
                    <img src={url} alt={`Picture ${i + 1}`} className="h-20 w-20 object-cover rounded-lg border border-surface-200 dark:border-surface-700" />
                    <button type="button" aria-label={`Remove picture ${i + 1}`} onClick={() => setPictures((all) => all.filter((_, k) => k !== i))}
                      className="absolute top-1 right-1 p-1 rounded-full bg-surface-900/80 text-white hover:bg-surface-900 focus:outline-none focus:ring-2 focus:ring-brand-500">
                      <X className="w-3.5 h-3.5" aria-hidden />
                    </button>
                  </li>
                ))}
              </ul>
            )}
            {reading > 0 && <p role="status" className="mb-2 text-sm text-surface-600 dark:text-surface-300">Reading the picture…</p>}
            {pictureProblem && <p role="alert" className="mb-2 text-sm text-error-700 dark:text-error-300">{pictureProblem}</p>}
            {cannotSee && (
              <div role="alert" className="flex flex-wrap items-center gap-2 mb-2 text-sm text-surface-700 dark:text-surface-300">
                <span>{chatModel?.name} cannot see pictures.</span>
                {seeing
                  ? <Button variant="secondary" size="sm" onClick={() => setSelectedModel(seeing.id)}>Use {seeing.name}</Button>
                  : <span>Load a vision model on the page Models, or start a new chat without pictures.</span>}
              </div>
            )}
            <div
              className="relative"
              onDragOver={(e) => e.preventDefault()}
              onDrop={(e) => {
                e.preventDefault();
                if (requestModelId && e.dataTransfer.files.length > 0) void addPictures([...e.dataTransfer.files]);
              }}
            >
              <input ref={pictureInput} type="file" accept="image/*" multiple hidden aria-label="Picture files"
                onChange={(e) => { void addPictures([...(e.target.files ?? [])]); e.target.value = ''; }} />
              <textarea
                  aria-label="Message"
                ref={inputRef}
                value={input}
                onChange={(e) => setInput(e.target.value)}
                onKeyPress={handleKeyPress}
                onPaste={(e) => {
                  const files = [...e.clipboardData.files].filter((file) => file.type.startsWith('image/'));
                  if (files.length === 0) return;  // Text is pasted as usual
                  e.preventDefault();
                  void addPictures(files);
                }}
                placeholder={requestModelId ? 'Type your message' : 'Select a loaded model to start chatting'}
                disabled={!requestModelId || chatMutation.isPending}
                rows={1}
                className="w-full resize-none rounded-2xl border border-surface-200 dark:border-surface-700 bg-surface-50 dark:bg-surface-800 px-4 py-3 pr-28 text-[15px] placeholder:text-surface-400 focus:outline-none focus:ring-2 focus:ring-brand-500 focus:border-transparent disabled:opacity-50 disabled:cursor-not-allowed"
                style={{ minHeight: '52px', maxHeight: '200px' }}
              />

              <div className="absolute right-2 bottom-2 flex items-center gap-1">
                <IconButton icon={<ImagePlus />} label="Add pictures" disabled={!requestModelId || chatMutation.isPending}
                  onClick={() => pictureInput.current?.click()} />
                <Button
                  variant="primary"
                  size="sm"
                  onClick={handleSend}
                  disabled={!canSend}
                  className="rounded-xl"
                  aria-label="Send"
                >
                  {chatMutation.isPending ? (
                    <StopCircle className="w-4 h-4" />
                  ) : (
                    <Send className="w-4 h-4" />
                  )}
                </Button>
              </div>
            </div>

            <p className="text-xs text-surface-500 mt-2 text-center">
              Press Enter to send, Shift+Enter for new line
            </p>
          </div>
        </div>
      </div>

      {/* Settings Panel */}
      <AnimatePresence>
        {showSettings && (
          <motion.div
            initial={{ width: 0, opacity: 0 }}
            animate={{ width: 320, opacity: 1 }}
            exit={{ width: 0, opacity: 0 }}
            className="border-l border-surface-200 dark:border-surface-800 bg-white dark:bg-surface-900 overflow-hidden"
          >
            <div className="h-full overflow-y-auto">
              <div className="p-4 border-b border-surface-200 dark:border-surface-800">
                <h3 className="font-semibold text-surface-900 dark:text-white flex items-center gap-2">
                  <Sliders className="w-4 h-4" />
                  Generation Settings
                </h3>
              </div>

              <div className="p-4 space-y-6">
                {/* Presets */}
                <div>
                  <label className="text-sm font-medium text-surface-700 dark:text-surface-300 mb-3 block">
                    Presets
                  </label>
                  <div className="grid grid-cols-2 gap-2">
                    {Object.entries(PRESETS).map(([key, preset]) => (
                      <button
                        key={key}
                        onClick={() => loadPreset(key)}
                        className={clsx(
                          'flex items-center gap-2 px-3 py-2 rounded-lg text-sm font-medium transition-all',
                          activePreset === key
                            ? 'bg-brand-100 dark:bg-brand-900/30 text-brand-700 dark:text-brand-300 ring-1 ring-brand-500'
                            : 'bg-surface-100 dark:bg-surface-800 text-surface-700 dark:text-surface-300 hover:bg-surface-200 dark:hover:bg-surface-700'
                        )}
                      >
                        <preset.icon className="w-4 h-4" />
                        {preset.name}
                      </button>
                    ))}
                  </div>
                </div>

                {/* Max Tokens */}
                <div>
                  <div className="flex justify-between mb-2">
                    <label htmlFor="chat-max-tokens" className="text-sm font-medium text-surface-700 dark:text-surface-300">
                      Max Tokens
                    </label>
                    <span className="text-sm text-surface-500">{settings.max_tokens}</span>
                  </div>
                  <input id="chat-max-tokens"
                    type="range"
                    min="64"
                    max="8192"
                    step="64"
                    value={settings.max_tokens}
                    onChange={(e) => setSettings(s => ({ ...s, max_tokens: parseInt(e.target.value) }))}
                    className="w-full accent-brand-500"
                  />
                  <p className="text-xs text-surface-500 mt-1">
                    Maximum length of the response
                  </p>
                </div>

                {/* Temperature */}
                <div>
                  <div className="flex justify-between mb-2">
                    <label htmlFor="chat-temperature" className="text-sm font-medium text-surface-700 dark:text-surface-300">
                      Temperature
                    </label>
                    <span className="text-sm text-surface-500">{settings.temperature.toFixed(2)}</span>
                  </div>
                  <input id="chat-temperature"
                    type="range"
                    min="0"
                    max="2"
                    step="0.05"
                    value={settings.temperature}
                    onChange={(e) => setSettings(s => ({ ...s, temperature: parseFloat(e.target.value) }))}
                    className="w-full accent-brand-500"
                  />
                  <div className="flex justify-between text-xs text-surface-500 mt-1">
                    <span>Focused</span>
                    <span>Creative</span>
                  </div>
                </div>

                {/* Top P */}
                <div>
                  <div className="flex justify-between mb-2">
                    <label htmlFor="chat-top-p" className="text-sm font-medium text-surface-700 dark:text-surface-300">
                      Top P
                    </label>
                    <span className="text-sm text-surface-500">{settings.top_p.toFixed(2)}</span>
                  </div>
                  <input id="chat-top-p"
                    type="range"
                    min="0"
                    max="1"
                    step="0.05"
                    value={settings.top_p}
                    onChange={(e) => setSettings(s => ({ ...s, top_p: parseFloat(e.target.value) }))}
                    className="w-full accent-brand-500"
                  />
                </div>

                {/* Repeat Penalty */}
                <div>
                  <div className="flex justify-between mb-2">
                    <label htmlFor="chat-repeat-penalty" className="text-sm font-medium text-surface-700 dark:text-surface-300">
                      Repeat Penalty
                    </label>
                    <span className="text-sm text-surface-500">{settings.repeat_penalty.toFixed(2)}</span>
                  </div>
                  <input id="chat-repeat-penalty"
                    type="range"
                    min="1.0"
                    max="2.0"
                    step="0.05"
                    value={settings.repeat_penalty}
                    onChange={(e) => setSettings(s => ({ ...s, repeat_penalty: parseFloat(e.target.value) }))}
                    className="w-full accent-brand-500"
                  />
                </div>

                {/* System Prompt */}
                <div>
                  <label htmlFor="chat-system-prompt" className="text-sm font-medium text-surface-700 dark:text-surface-300 mb-2 block">
                    System Prompt
                  </label>
                  <textarea id="chat-system-prompt"
                    value={settings.system_prompt}
                    onChange={(e) => setSettings(s => ({ ...s, system_prompt: e.target.value }))}
                    rows={4}
                    className="w-full rounded-lg border border-surface-200 dark:border-surface-700 bg-surface-50 dark:bg-surface-800 px-3 py-2 text-sm resize-none focus:outline-none focus:ring-2 focus:ring-brand-500"
                  />
                </div>

                {/* Advanced Features */}
                <div className="pt-4 border-t border-surface-200 dark:border-surface-800">
                  <h4 className="text-sm font-medium text-surface-700 dark:text-surface-300 mb-3 flex items-center gap-2">
                    <Layers className="w-4 h-4" />
                    Advanced Features
                  </h4>

                  {/* Streaming */}
                  <label className="flex items-center justify-between cursor-pointer mb-4">
                    <div>
                      <span className="text-sm text-surface-600 dark:text-surface-400 flex items-center gap-2">
                        <Radio className="w-4 h-4" />
                        Real-time Streaming
                      </span>
                      <p className="text-xs text-surface-500 mt-0.5">
                        See tokens as they're generated
                      </p>
                    </div>
                    <Toggle
                      checked={settings.use_streaming}
                      ariaLabel="Real-time streaming"
                      onChange={(checked) => setSettings(s => ({ ...s, use_streaming: checked }))}
                    />
                  </label>


                  {/* Chat cache */}
                  <label className="flex items-center justify-between cursor-pointer mb-4">
                    <div>
                      <span className="text-sm text-surface-600 dark:text-surface-400 flex items-center gap-2">
                        <Layers className="w-4 h-4" />
                        Chat Cache
                      </span>
                      <p className="text-xs text-surface-500 mt-0.5">
                        Keeps the conversation in memory, so follow-ups start faster
                      </p>
                    </div>
                    <Toggle
                      checked={settings.use_context_cache}
                      ariaLabel="Chat cache"
                      onChange={(checked) => setSettings(s => ({ ...s, use_context_cache: checked }))}
                    />
                  </label>

                  {/* Extended Thinking */}
                  <label className="flex items-center justify-between cursor-pointer mb-3">
                    <div>
                      <span className="text-sm text-surface-600 dark:text-surface-400 flex items-center gap-2">
                        <Lightbulb className="w-4 h-4" />
                        Extended Thinking
                      </span>
                      <p className="text-xs text-surface-500 mt-0.5">
                        Model shows reasoning steps
                      </p>
                    </div>
                    <Toggle
                      checked={settings.enable_extended_thinking}
                      ariaLabel="Extended thinking"
                      onChange={(checked) => setSettings(s => ({ ...s, enable_extended_thinking: checked }))}
                    />
                  </label>

                  {/* Thinking Budget (only shown when extended thinking is enabled) */}
                  {settings.enable_extended_thinking && (
                    <div className="ml-6 mb-4">
                      <div className="flex justify-between mb-1">
                        <label htmlFor="chat-thinking-budget" className="text-xs font-medium text-surface-600 dark:text-surface-400">
                          Thinking Budget
                        </label>
                        <span className="text-xs text-surface-500">{settings.thinking_budget_tokens} tokens</span>
                      </div>
                      <input id="chat-thinking-budget"
                        type="range"
                        min="256"
                        max="4096"
                        step="256"
                        value={settings.thinking_budget_tokens}
                        onChange={(e) => setSettings(s => ({ ...s, thinking_budget_tokens: parseInt(e.target.value) }))}
                        className="w-full accent-amber-500"
                      />
                    </div>
                  )}
                </div>

                {/* Display Settings */}
                <div className="pt-4 border-t border-surface-200 dark:border-surface-800">
                  <h4 className="text-sm font-medium text-surface-700 dark:text-surface-300 mb-3 flex items-center gap-2">
                    <Eye className="w-4 h-4" />
                    Display
                  </h4>
                  <label className="flex items-center justify-between cursor-pointer">
                    <span className="text-sm text-surface-600 dark:text-surface-400">
                      Filter Chain-of-Thought
                    </span>
                    <Toggle
                      checked={settings.filter_chain_of_thought}
                      onChange={(checked) => setSettings(s => ({ ...s, filter_chain_of_thought: checked }))}
                    />
                  </label>
                  <p className="text-xs text-surface-500 mt-1 ml-0">
                    Hide reasoning tags from display (still visible in Extended Thinking)
                  </p>
                </div>
              </div>
            </div>
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}
