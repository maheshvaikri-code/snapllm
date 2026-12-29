// ============================================================================
// SnapLLM - Sidebar Navigation
// ============================================================================

import React from 'react';
import { NavLink, useLocation } from 'react-router-dom';
import { motion, AnimatePresence } from 'framer-motion';
import { clsx } from 'clsx';
import {
  LayoutDashboard,
  MessageSquare,
  Image,
  Eye,
  Boxes,
  GitCompare,
  Code2,
  Settings,
  Info,
  Layers,
  ListChecks,
  HelpCircle,
  BookOpen,
  ChevronLeft,
  ChevronRight,
  Zap,
  FileSearch,
  BarChart3,
  KeyRound,
  Coins,
  Network,
  ScrollText,
  AudioLines, Bell, LogIn, ShieldCheck, Users2,
  Waypoints, Wrench,
} from 'lucide-react';
import { canOpen, useMe, useSignInNeeded } from '../../lib/roles';
import { useAppStore, useMetricsStore } from '../../store';
import { Tooltip } from '../ui';

const navigationGroups = [
  {
    id: 'overview',
    label: 'Overview',
    items: [
      { path: '/', icon: LayoutDashboard, label: 'Dashboard' },
    ],
  },
  {
    id: 'use',
    label: 'Use',
    items: [
      { path: '/chat', icon: MessageSquare, label: 'Chat' },
      { path: '/documents', icon: FileSearch, label: 'Documents' },
      { path: '/images', icon: Image, label: 'Images' },
      { path: '/vision', icon: Eye, label: 'Vision' },
      { path: '/speech', icon: AudioLines, label: 'Speech' },
      { path: '/contexts', icon: Layers, label: 'Contexts' },
      { path: '/batch', icon: ListChecks, label: 'Batch Processing' },
    ],
  },
  {
    id: 'models',
    label: 'Models',
    items: [
      { path: '/models', icon: Boxes, label: 'Models' },
      { path: '/compare', icon: GitCompare, label: 'A/B Compare' },
      { path: '/switch', icon: Zap, label: 'Quick Switch' },
      { path: '/routes', icon: Waypoints, label: 'Routes' },
      { path: '/servers', icon: Network, label: 'Servers' },
      { path: '/tools', icon: Wrench, label: 'Tools' },
    ],
  },
  {
    id: 'access',
    label: 'Access & Usage',
    items: [
      { path: '/keys', icon: KeyRound, label: 'API Keys' },
      { path: '/my-keys', icon: KeyRound, label: 'My API Keys' },
      { path: '/teams', icon: Users2, label: 'Teams' },
      { path: '/guardrails', icon: ShieldCheck, label: 'Guardrails' },
      { path: '/sign-on', icon: LogIn, label: 'Single Sign-On' },
      { path: '/usage', icon: Coins, label: 'Usage' },
      { path: '/metrics', icon: BarChart3, label: 'Metrics' },
      { path: '/alerts', icon: Bell, label: 'Alerts' },
      { path: '/audit', icon: ScrollText, label: 'Audit Log' },
    ],
  },
  {
    id: 'developer',
    label: 'Developer',
    items: [
      { path: '/playground', icon: Code2, label: 'API Playground' },
      { path: '/docs/api', icon: BookOpen, label: 'API Docs' },
    ],
  },
];

const bottomNavItems = [
  { path: '/settings', icon: Settings, label: 'Server Settings' },
  { path: '/about', icon: Info, label: 'About' },
  { path: '/help', icon: HelpCircle, label: 'Help & Docs' },
];

export const Sidebar: React.FC = () => {
  const location = useLocation();
  const { sidebarCollapsed, toggleSidebar } = useAppStore();
  const { isConnected } = useMetricsStore();
  const me = useMe();
  const role = me?.role;
  const signedOut = useSignInNeeded() !== undefined;
  const groups = (signedOut ? [] : navigationGroups)
    .map((group) => ({ ...group, items: group.items.filter((item) => canOpen(role, item.path) && (item.path !== '/my-keys' || me?.personal_keys)) }))
    .filter((group) => group.items.length > 0);

  return (
    <aside
      className={clsx(
        'sidebar flex flex-col',
        sidebarCollapsed && 'sidebar-collapsed'
      )}
    >
      {/* Logo & Brand */}
      <div className={clsx(
        "flex items-center border-b border-surface-200 dark:border-surface-800",
        sidebarCollapsed ? "flex-col h-24 py-3 px-2" : "justify-between h-20 px-4"
      )}>
        <AnimatePresence mode="wait">
          {!sidebarCollapsed ? (
            <motion.div
              initial={{ opacity: 0 }}
              animate={{ opacity: 1 }}
              exit={{ opacity: 0 }}
              className="flex items-end gap-1"
            >
              <img
                src="/snapllm-logo.png"
                alt="SnapLLM"
                className="h-12 w-auto"
              />
              <span className="text-[10px] font-bold text-orange-700 dark:text-orange-400 tracking-wider mb-1">(BETA)</span>
            </motion.div>
          ) : (
            <motion.div
              initial={{ opacity: 0 }}
              animate={{ opacity: 1 }}
              exit={{ opacity: 0 }}
              className="relative flex items-center justify-center"
            >
              <img
                src="/snapllm-icon.png"
                alt="SnapLLM"
                className="h-12 w-12"
              />
              <span className="absolute -bottom-1 -right-1 text-[7px] font-bold text-orange-700 dark:text-orange-400">(BETA)</span>
            </motion.div>
          )}
        </AnimatePresence>

        <button
          onClick={toggleSidebar}
          aria-label={sidebarCollapsed ? 'Expand sidebar' : 'Collapse sidebar'}
          className={clsx(
            "p-1.5 rounded-lg hover:bg-surface-100 dark:hover:bg-surface-800 text-surface-500",
            sidebarCollapsed && "mt-1"
          )}
        >
          {sidebarCollapsed ? (
            <ChevronRight className="w-4 h-4" />
          ) : (
            <ChevronLeft className="w-4 h-4" />
          )}
        </button>
      </div>

      {/* Navigation */}
      <nav aria-label="Pages" className="fade-below flex-1 overflow-y-auto pt-3 pb-8 px-2 space-y-4 scrollbar-thin">
        {groups.map((group) => (
          <div key={group.id}>
            <AnimatePresence>
              {!sidebarCollapsed && (
                <motion.p
                  aria-hidden
                  initial={{ opacity: 0 }}
                  animate={{ opacity: 1 }}
                  exit={{ opacity: 0 }}
                  className="px-3 mb-1 text-2xs font-semibold text-surface-500 uppercase tracking-wider"
                >
                  {group.label}
                </motion.p>
              )}
            </AnimatePresence>
            <ul className="space-y-0.5" aria-label={group.label}>
              {group.items.map((item) => (
                <li key={item.path}>
                  <NavItem
                    {...item}
                    isActive={location.pathname === item.path}
                    isCollapsed={sidebarCollapsed}
                  />
                </li>
              ))}
            </ul>
          </div>
        ))}
      </nav>

      {/* Bottom Navigation */}
      <nav aria-label="Settings and help" className="border-t border-surface-200 dark:border-surface-800 p-2 space-y-0.5">
        {bottomNavItems.map((item) => (
          <NavItem
            key={item.path}
            {...item}
            isActive={location.pathname === item.path}
            isCollapsed={sidebarCollapsed}
          />
        ))}
      </nav>

      {/* System Status */}
      <div className="border-t border-surface-200 dark:border-surface-800 p-3">
        <AnimatePresence mode="wait">
          {!sidebarCollapsed ? (
            <motion.div
              initial={{ opacity: 0 }}
              animate={{ opacity: 1 }}
              exit={{ opacity: 0 }}
              className="flex items-center justify-between"
            >
              <div className="flex items-center gap-2">
                <div className={clsx(
                  'w-2 h-2 rounded-full',
                  isConnected ? 'bg-success-500 animate-pulse' : 'bg-error-500'
                )} />
                <span className="text-xs text-surface-500">
                  {isConnected ? 'Server is running' : 'Server is offline'}
                </span>
              </div>
            </motion.div>
          ) : (
            <motion.div
              initial={{ opacity: 0 }}
              animate={{ opacity: 1 }}
              exit={{ opacity: 0 }}
              className="flex justify-center"
            >
              <div className={clsx(
                'w-3 h-3 rounded-full',
                isConnected ? 'bg-success-500 animate-pulse' : 'bg-error-500'
              )} />
            </motion.div>
          )}
        </AnimatePresence>
      </div>
    </aside>
  );
};

// Navigation Item Component
interface NavItemProps {
  path: string;
  icon: React.ComponentType<{ className?: string }>;
  label: string;
  isActive: boolean;
  isCollapsed: boolean;
}

const NavItem: React.FC<NavItemProps> = ({
  path,
  icon: Icon,
  label,
  isActive,
  isCollapsed,
}) => {
  const content = (
    <NavLink
      to={path}
      aria-label={isCollapsed ? label : undefined}
      className={clsx(
        'flex items-center gap-3 px-3 py-2 text-sm rounded-lg transition-all duration-200',
        'group relative',
        isActive
          ? 'bg-brand-50 dark:bg-brand-900/20 text-brand-600 dark:text-brand-400 font-medium'
          : 'text-surface-600 dark:text-surface-400 hover:bg-surface-100 dark:hover:bg-surface-800',
        isCollapsed && 'justify-center'
      )}
    >
      {/* Active indicator */}
      {isActive && (
        <motion.div
          layoutId="activeIndicator"
          className="absolute left-0 inset-y-0 my-auto w-1 h-6 bg-brand-500 rounded-r-full"
        />
      )}

      <Icon className={clsx(
        'w-5 h-5 flex-shrink-0',
        isActive ? 'text-brand-600 dark:text-brand-400' : 'text-surface-500 group-hover:text-surface-700 dark:group-hover:text-surface-300'
      )} />

      <AnimatePresence>
        {!isCollapsed && (
          <motion.div
            initial={{ opacity: 0, width: 0 }}
            animate={{ opacity: 1, width: 'auto' }}
            exit={{ opacity: 0, width: 0 }}
            className="flex-1 flex items-center justify-between overflow-hidden"
          >
            <span className="truncate">{label}</span>
          </motion.div>
        )}
      </AnimatePresence>
    </NavLink>
  );

  if (isCollapsed) {
    return (
      <Tooltip content={label} position="right">
        {content}
      </Tooltip>
    );
  }

  return content;
};

export default Sidebar;
