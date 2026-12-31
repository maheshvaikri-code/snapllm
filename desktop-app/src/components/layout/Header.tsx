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
  ChevronDown,
  Check,
  Cpu,
  CheckCircle2,
  AlertTriangle,
  AlertCircle,
  Info,
  X,
  LogOut,
} from 'lucide-react';
import toast from 'react-hot-toast';
import { speed } from '../../lib/format';
import { getConfig, handleApiError, signOut } from '../../lib/api';
import { hasContent } from '../../lib/browserData';
import { roleTitle, useMe } from '../../lib/roles';
import { useAppStore, useModelStore, useMetricsStore } from '../../store';
import { IconButton, Badge } from '../ui';
import { ModelQuickSwitcher } from '../models/ModelQuickSwitcher';

// Page titles mapping
const pageTitles: Record<string, string> = {
  '/': 'Dashboard',
  '/chat': 'Chat',
  '/images': 'Images',
  '/vision': 'Vision',
  '/speech': 'Speech',
  '/documents': 'Documents',
  '/contexts': 'Contexts',
  '/models': 'Models',
  '/compare': 'A/B Compare',
  '/switch': 'Quick Switch',
  '/routes': 'Routes',
  '/servers': 'Servers',
  '/tools': 'Tools',
  '/playground': 'API Playground',
  '/batch': 'Batch Processing',
  '/metrics': 'Metrics',
  '/keys': 'API Keys',
  '/my-keys': 'My API Keys',
  '/teams': 'Teams',
  '/alerts': 'Alerts',
  '/guardrails': 'Guardrails',
  '/sign-on': 'Single Sign-On',
  '/usage': 'Usage',
  '/audit': 'Audit Log',
  '/docs/api': 'API Docs',
  '/settings': 'Server Settings',
  '/about': 'About',
  '/help': 'Help & Docs',
};

export const Header: React.FC = () => {
  const location = useLocation();
  const navigate = useNavigate();
  const { theme, setTheme, setCommandPaletteOpen, notifications, markNotificationRead, clearNotifications } = useAppStore();
  const { models, activeModelId } = useModelStore();
  const { isConnected } = useMetricsStore();
  const me = useMe();
  const readsConfig = me === undefined || me.role === 'admin' || me.role === 'operator';
  const { data: config } = useQuery({ queryKey: ['config'], queryFn: getConfig, enabled: isConnected && readsConfig });

  const [showModelSwitcher, setShowModelSwitcher] = useState(false);
  const [showNotifications, setShowNotifications] = useState(false);
  const [showThemeMenu, setShowThemeMenu] = useState(false);

  const pageTitle = pageTitles[location.pathname] ?? 'SnapLLM';
  const activeModel = models.find((m) => m.id === activeModelId);
  const lastSpeed = speed(activeModel?.performance?.tokensPerSecond);
  const unreadNotifications = notifications.filter((n) => !n.read).length;

  useEffect(() => { document.title = pageTitle === 'SnapLLM' ? 'SnapLLM' : `${pageTitle} - SnapLLM`; }, [pageTitle]);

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
      {/* The model that answers when none is chosen. A chat has its own choice */}
      <div className="min-w-0 flex-1 max-w-md mr-3">
        {location.pathname !== '/chat' && <button
          onClick={() => setShowModelSwitcher(true)}
          aria-haspopup="dialog"
          className="w-full flex items-center gap-3 px-3 py-2 rounded-xl text-left bg-surface-100 dark:bg-surface-800 border border-surface-200 dark:border-surface-700 hover:border-brand-500 dark:hover:border-brand-500 transition-colors"
        >
          <Cpu className={clsx('w-5 h-5 shrink-0', activeModel ? 'text-brand-600 dark:text-brand-400' : 'text-surface-400')} />
          <span className="flex-1 min-w-0">
            <span className="hidden sm:block text-xs leading-4 text-surface-600 dark:text-surface-300">
              {activeModel ? 'Active model' : 'No model chosen'}
            </span>
            <span className="block truncate text-sm font-medium text-surface-900 dark:text-surface-100">
              {activeModel?.name ?? 'Choose a model'}
            </span>
            {activeModel && <span className="sr-only">Switch model</span>}
          </span>
          {lastSpeed && <span className="hidden lg:block text-xs text-surface-600 dark:text-surface-300" title="Speed of the last answer">{lastSpeed}</span>}
          <ChevronDown className="w-4 h-4 shrink-0 text-surface-500" />
        </button>}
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
              onClick={() => {
                if (hasContent() && !window.confirm('Sign out? The chats, pictures and agents in this browser are deleted, so that the next person does not see them.')) return;
                signOut().catch((error) => toast.error(handleApiError(error)));
              }}
            />
          </>
        )}
        {/* Whether chats can go to the internet */}
        {config && (
          <div
            className="hidden lg:flex items-center"
            title={config.cloud_providers ? 'Chats can go to the cloud providers you connected' : 'Chats never go to cloud providers'}
          >
            <Badge variant={config.cloud_providers ? 'warning' : 'info'}>
              {config.cloud_providers ? 'Cloud allowed' : 'No cloud'}
            </Badge>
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
      <p role="status" className="sr-only">{pageTitle}</p>
    </header>
  );
};

export default Header;
