// ============================================================================
// SnapLLM - Header Component
// ============================================================================

import React, { useEffect, useState } from 'react';
import { useLocation, useNavigate } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { motion, AnimatePresence } from 'framer-motion';
import { clsx } from 'clsx';
import {
  Search,
  Bell,
  Moon,
  Sun,
  Monitor,
  Zap,
  ChevronDown,
  Check,
  Cpu,
  HardDrive,
  Activity,
  CheckCircle2,
  AlertTriangle,
  AlertCircle,
  Info,
  X,
  LogOut,
} from 'lucide-react';
import toast from 'react-hot-toast';
import { getConfig, handleApiError, signOut } from '../../lib/api';
import { roleTitle, useMe } from '../../lib/roles';
import { useAppStore, useModelStore, useMetricsStore } from '../../store';
import { IconButton, Badge } from '../ui';
import { ModelQuickSwitcher } from '../models/ModelQuickSwitcher';

// Page titles mapping
const pageTitles: Record<string, { title: string; description: string }> = {
  '/': { title: 'Dashboard', description: 'System overview and health monitoring' },
  '/chat': { title: 'Chat', description: 'Text generation with LLMs' },
  '/images': { title: 'Image Studio', description: 'Generate images with Stable Diffusion' },
  '/vision': { title: 'Vision', description: 'Multimodal image understanding' },
  '/contexts': { title: 'Contexts', description: 'Manage reusable KV cache contexts' },
  '/models': { title: 'Model Hub', description: 'Load and manage AI models' },
  '/compare': { title: 'A/B Compare', description: 'Compare model outputs side by side' },
  '/switch': { title: 'Quick Switch', description: 'Ultra-fast model switching' },
  '/routes': { title: 'Routes', description: 'Names that stand for models' },
  '/servers': { title: 'Servers', description: 'Models on other servers' },
  '/playground': { title: 'API Playground', description: 'Interactive API testing' },
  '/batch': { title: 'Batch Processing', description: 'Process multiple prompts' },
  '/metrics': { title: 'Metrics', description: 'Performance analytics and monitoring' },
  '/keys': { title: 'API Keys', description: 'Keys and limits for people and apps' },
  '/sign-on': { title: 'Single Sign-On', description: 'Sign in with company accounts' },
  '/usage': { title: 'Usage', description: 'Requests and tokens' },
  '/audit': { title: 'Audit Log', description: 'Who changed what' },
  '/docs/api': { title: 'API Docs', description: 'Local API endpoint reference' },
  '/settings': { title: 'Server Settings', description: 'Runtime defaults and feature flags' },
  '/about': { title: 'About', description: 'Legacy server snapshot and build highlights' },
  '/help': { title: 'Help & Docs', description: 'Documentation and support' },
};

export const Header: React.FC = () => {
  const location = useLocation();
  const navigate = useNavigate();
  const { theme, setTheme, setCommandPaletteOpen, notifications, markNotificationRead, clearNotifications } = useAppStore();
  const { models, activeModelId, setActiveModel } = useModelStore();
  const { systemMetrics, isConnected } = useMetricsStore();
  const me = useMe();
  const readsConfig = me === undefined || me.role === 'admin' || me.role === 'operator';
  const { data: config } = useQuery({ queryKey: ['config'], queryFn: getConfig, enabled: isConnected && readsConfig });

  const [showModelSwitcher, setShowModelSwitcher] = useState(false);
  const [showNotifications, setShowNotifications] = useState(false);
  const [showThemeMenu, setShowThemeMenu] = useState(false);

  const pageInfo = pageTitles[location.pathname] || { title: 'SnapLLM', description: '' };
  const activeModel = models.find((m) => m.id === activeModelId);
  const loadedModels = models.filter((m) => m.status === 'ready');
  const unreadNotifications = notifications.filter((n) => !n.read).length;

  useEffect(() => { document.title = pageInfo.title === 'SnapLLM' ? 'SnapLLM' : `${pageInfo.title} - SnapLLM`; }, [pageInfo.title]);

  useEffect(() => {
    if (!showNotifications && !showThemeMenu) return;
    const close = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      setShowNotifications(false);
      setShowThemeMenu(false);
    };
    document.addEventListener('keydown', close);
    return () => document.removeEventListener('keydown', close);
  }, [showNotifications, showThemeMenu]);

  const themeOptions = [
    { value: 'light', icon: Sun, label: 'Light' },
    { value: 'dark', icon: Moon, label: 'Dark' },
    { value: 'system', icon: Monitor, label: 'System' },
  ];

  return (
    <header className="header">
      {/* Left Section - Page Title & Breadcrumb */}
      <div className="flex items-center gap-4">
        <div>
          <h1 className="text-lg font-semibold text-surface-900 dark:text-surface-100">
            {pageInfo.title}
          </h1>
          <p className="text-sm text-surface-500">{pageInfo.description}</p>
        </div>
      </div>

      {/* Center Section - Quick Model Switcher */}
      <div className="flex-1 max-w-xl mx-8">
        <button
          onClick={() => setShowModelSwitcher(true)}
          className={clsx(
            'w-full flex items-center gap-3 px-4 py-2.5 rounded-xl',
            'bg-surface-100 dark:bg-surface-800',
            'border border-surface-200 dark:border-surface-700',
            'hover:border-brand-500 dark:hover:border-brand-500',
            'transition-all duration-200',
            'group'
          )}
        >
          <div className="flex items-center gap-2 flex-1">
            <div className={clsx(
              'w-8 h-8 rounded-lg flex items-center justify-center',
              activeModel
                ? 'bg-gradient-to-br from-brand-500/20 to-ai-purple/20'
                : 'bg-surface-200 dark:bg-surface-700'
            )}>
              <Cpu className={clsx(
                'w-4 h-4',
                activeModel ? 'text-brand-600 dark:text-brand-400' : 'text-surface-400'
              )} />
            </div>

            <div className="flex-1 min-w-0 text-left">
              <div className="flex items-center gap-2">
                <span className="truncate text-sm font-medium text-surface-900 dark:text-surface-100">
                  {activeModel?.name || 'Select Model'}
                </span>
                {activeModel && (
                  <Badge variant="success" dot>
                    {activeModel.performance?.tokensPerSecond?.toFixed(0) || '—'} tok/s
                  </Badge>
                )}
              </div>
              <span className="block truncate text-xs text-surface-600 dark:text-surface-300">
                {loadedModels.length} models loaded • Press{' '}
                <kbd className="px-1 py-0.5 bg-surface-200 dark:bg-surface-700 rounded text-2xs">⌘K</kbd>
                {' '}to switch
              </span>
            </div>
          </div>

          <div className="flex items-center gap-2">
            <Zap className="w-4 h-4 text-warning-500" />
            <span className="text-xs font-medium text-warning-600 dark:text-warning-400">
              loaded
            </span>
            <ChevronDown className="w-4 h-4 text-surface-400 group-hover:text-surface-600" />
          </div>
        </button>
      </div>

      {/* Right Section - Actions */}
      <div className="flex items-center gap-2">
        {me && me.id !== 'admin' && (
          <div className="hidden lg:flex items-center" title={`${me.signed_in ? 'Signed in' : 'Connected'} as ${me.name}`}>
            <Badge>{roleTitle(me.role)}</Badge>
          </div>
        )}
        {me?.signed_in && (
          <>
            <span className="hidden 2xl:block max-w-48 truncate text-sm text-surface-600 dark:text-surface-300">{me.name}</span>
            <IconButton
              icon={<LogOut className="w-5 h-5" />}
              label={`Sign out ${me.name}`}
              onClick={() => { signOut().catch((error) => toast.error(handleApiError(error))); }}
            />
          </>
        )}
        {/* Whether chats can go to the internet */}
        {config && (
          <div className="hidden lg:flex items-center">
            <Badge variant={config.cloud_providers ? 'warning' : 'info'}>
              {config.cloud_providers ? 'Cloud allowed' : 'No cloud'}
            </Badge>
          </div>
        )}

        {/* System Status */}
        {systemMetrics && (
          <div className="hidden lg:flex items-center gap-4 px-3 py-1.5 rounded-lg bg-surface-100 dark:bg-surface-800 mr-2">
            <div className="flex items-center gap-1.5">
              <Cpu className="w-3.5 h-3.5 text-surface-400" />
              <span className="text-xs text-surface-600 dark:text-surface-400">
                {systemMetrics.cpuUsage?.toFixed(0) || 0}%
              </span>
            </div>
            <div className="flex items-center gap-1.5">
              <HardDrive className="w-3.5 h-3.5 text-surface-400" />
              <span className="text-xs text-surface-600 dark:text-surface-400">
                {(systemMetrics.memoryTotal ? ((systemMetrics.memoryUsage || 0) / systemMetrics.memoryTotal) * 100 : 0).toFixed(0)}%
              </span>
            </div>
            {systemMetrics.gpuUsage !== undefined && (
              <div className="flex items-center gap-1.5">
                <Activity className="w-3.5 h-3.5 text-brand-500" />
                <span className="text-xs text-brand-600 dark:text-brand-400">
                  GPU {systemMetrics.gpuUsage?.toFixed(0) || 0}%
                </span>
              </div>
            )}
          </div>
        )}

        {/* Command Palette Trigger */}
        <IconButton
          icon={<Search className="w-5 h-5" />}
          label="Search (⌘K)"
          onClick={() => setCommandPaletteOpen(true)}
        />

        {/* Theme Switcher */}
        <div className="relative">
          <IconButton
            icon={theme === 'dark' ? <Moon className="w-5 h-5" /> : <Sun className="w-5 h-5" />}
            label="Theme"
            aria-expanded={showThemeMenu}
            onClick={() => setShowThemeMenu(!showThemeMenu)}
          />
          <AnimatePresence>
            {showThemeMenu && (
              <>
                <div className="fixed inset-0 z-40" onClick={() => setShowThemeMenu(false)} />
                <motion.div
                  initial={{ opacity: 0, y: -10 }}
                  animate={{ opacity: 1, y: 0 }}
                  exit={{ opacity: 0, y: -10 }}
                  className="absolute right-0 mt-2 w-36 card p-1 z-50"
                >
                  {themeOptions.map((option) => (
                    <button
                      key={option.value}
                      aria-pressed={theme === option.value}
                      onClick={() => {
                        setTheme(option.value as 'light' | 'dark' | 'system');
                        setShowThemeMenu(false);
                      }}
                      className={clsx(
                        'w-full flex items-center gap-2 px-3 py-2 rounded-lg text-sm',
                        theme === option.value
                          ? 'bg-brand-50 dark:bg-brand-900/20 text-brand-600 dark:text-brand-400'
                          : 'hover:bg-surface-100 dark:hover:bg-surface-800 text-surface-700 dark:text-surface-300'
                      )}
                    >
                      <option.icon className="w-4 h-4" />
                      {option.label}
                      {theme === option.value && <Check className="w-4 h-4 ml-auto" />}
                    </button>
                  ))}
                </motion.div>
              </>
            )}
          </AnimatePresence>
        </div>

        {/* Notifications */}
        <div className="relative">
          <IconButton
            icon={
              <div className="relative">
                <Bell className="w-5 h-5" />
                {unreadNotifications > 0 && (
                  <span className="absolute -top-1 -right-1 w-4 h-4 bg-error-500 text-white text-2xs rounded-full flex items-center justify-center">
                    {unreadNotifications > 9 ? '9+' : unreadNotifications}
                  </span>
                )}
              </div>
            }
            label={unreadNotifications > 0 ? `Notifications, ${unreadNotifications} unread` : 'Notifications'}
            aria-expanded={showNotifications}
            onClick={() => setShowNotifications(!showNotifications)}
          />
          <AnimatePresence>
            {showNotifications && (
              <>
                <div className="fixed inset-0 z-40" onClick={() => setShowNotifications(false)} />
                <motion.div
                  role="dialog"
                  aria-label="Notifications"
                  initial={{ opacity: 0, y: -10 }}
                  animate={{ opacity: 1, y: 0 }}
                  exit={{ opacity: 0, y: -10 }}
                  className="absolute right-0 mt-2 w-80 max-w-[calc(100vw-2rem)] card p-2 z-50"
                >
                  <div className="flex items-center justify-between px-2 py-1">
                    <h2 className="text-sm font-semibold text-surface-900 dark:text-surface-100">Notifications</h2>
                    {notifications.length > 0 && (
                      <button
                        type="button"
                        className="text-xs text-brand-600 hover:underline"
                        onClick={clearNotifications}
                      >
                        Clear all
                      </button>
                    )}
                  </div>
                  {notifications.length === 0 ? (
                    <p className="px-2 py-6 text-center text-sm text-surface-500">No notifications</p>
                  ) : (
                    <ul className="mt-1 max-h-80 overflow-y-auto space-y-1" aria-live="polite">
                      {notifications.map((notification) => {
                        const Icon = notification.type === 'success'
                          ? CheckCircle2
                          : notification.type === 'warning'
                            ? AlertTriangle
                            : notification.type === 'error' ? AlertCircle : Info;
                        return (
                          <li key={notification.id}>
                            <button
                              type="button"
                              className={clsx(
                                'w-full text-left rounded-lg p-2 flex gap-2 hover:bg-surface-100 dark:hover:bg-surface-800',
                                !notification.read && 'bg-brand-50/60 dark:bg-brand-900/10'
                              )}
                              onClick={() => {
                                markNotificationRead(notification.id);
                                if (notification.actionUrl) {
                                  navigate(notification.actionUrl);
                                  setShowNotifications(false);
                                }
                              }}
                            >
                              <Icon className="w-4 h-4 mt-0.5 text-surface-500 shrink-0" aria-hidden="true" />
                              <span className="min-w-0 flex-1">
                                <span className="block text-xs font-medium text-surface-900 dark:text-surface-100">{notification.title}</span>
                                <span className="block text-xs text-surface-500 break-words">{notification.message}</span>
                              </span>
                              {!notification.read && <span className="w-2 h-2 mt-1 rounded-full bg-brand-500 shrink-0" aria-label="Unread" />}
                            </button>
                          </li>
                        );
                      })}
                    </ul>
                  )}
                  <button
                    type="button"
                    aria-label="Close notifications"
                    className="absolute top-2 right-2 p-1 text-surface-400 hover:text-surface-700"
                    onClick={() => setShowNotifications(false)}
                  >
                    <X className="w-3.5 h-3.5" />
                  </button>
                </motion.div>
              </>
            )}
          </AnimatePresence>
        </div>
      </div>

      {/* Model Quick Switcher Modal */}
      <ModelQuickSwitcher
        isOpen={showModelSwitcher}
        onClose={() => setShowModelSwitcher(false)}
      />
      {/* Tells screen readers that another page is shown */}
      <p role="status" className="sr-only">{pageInfo.title}</p>
    </header>
  );
};

export default Header;
