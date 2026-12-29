// ============================================================================
// SnapLLM - Main Application Entry
// Premium Multi-Model AI Platform
// ============================================================================

import React from 'react';
import { MotionConfig } from 'framer-motion';
import { BrowserRouter, Routes, Route } from 'react-router-dom';

// Layout
import { Layout } from './components/layout/Layout';

// Pages
import Dashboard from './pages/Dashboard';
import Models from './pages/Models';
import Chat from './pages/Chat';
import Images from './pages/Images';
import Vision from './pages/Vision';
import Speech from './pages/Speech';
import Compare from './pages/Compare';
import QuickSwitch from './pages/QuickSwitch';
import RoutesPage from './pages/Routes';
import Servers from './pages/Servers';
import Tools from './pages/Tools';
import Contexts from './pages/Contexts';
import Documents from './pages/Documents';
import Playground from './pages/Playground';
import BatchProcessing from './pages/BatchProcessing';
import Metrics from './pages/Metrics';
import MyKeys from './pages/MyKeys';
import ApiKeys from './pages/ApiKeys';
import Teams from './pages/Teams';
import Alerts from './pages/Alerts';
import Guardrails from './pages/Guardrails';
import Usage from './pages/Usage';
import Audit from './pages/Audit';
import SignOn from './pages/SignOn';
import SettingsPage from './pages/Settings';
import AboutPage from './pages/About';
import Help from './pages/Help';
import ApiDocs from './pages/ApiDocs';

// Components
import ErrorBoundary from './components/ErrorBoundary';
import { ensureDaemonRunning } from './lib/daemon';

// ============================================================================
// Main App Component
// ============================================================================

function App() {
  React.useEffect(() => { void ensureDaemonRunning(); }, []);

  return (
    <ErrorBoundary>
      <MotionConfig reducedMotion="user">
        <BrowserRouter>
          <Routes>
            <Route element={<Layout />}>
              {/* Dashboard */}
              <Route path="/" element={<Dashboard />} />

              {/* GenAI Studio */}
              <Route path="/chat" element={<Chat />} />
              <Route path="/images" element={<Images />} />
              <Route path="/vision" element={<Vision />} />
              <Route path="/speech" element={<Speech />} />

              {/* Model Hub */}
              <Route path="/models" element={<Models />} />
              <Route path="/compare" element={<Compare />} />
              <Route path="/switch" element={<QuickSwitch />} />

              <Route path="/routes" element={<RoutesPage />} />
              <Route path="/servers" element={<Servers />} />
              <Route path="/tools" element={<Tools />} />

              {/* Advanced */}
              <Route path="/documents" element={<Documents />} />
              <Route path="/contexts" element={<Contexts />} />
              {/* Developer */}
              <Route path="/playground" element={<Playground />} />
              <Route path="/batch" element={<BatchProcessing />} />
              <Route path="/metrics" element={<Metrics />} />

              {/* Access */}
              <Route path="/keys" element={<ApiKeys />} />
              <Route path="/my-keys" element={<MyKeys />} />
              <Route path="/teams" element={<Teams />} />
              <Route path="/alerts" element={<Alerts />} />
              <Route path="/guardrails" element={<Guardrails />} />
              <Route path="/sign-on" element={<SignOn />} />
              <Route path="/usage" element={<Usage />} />
              <Route path="/audit" element={<Audit />} />

              {/* Settings & Help */}
              <Route path="/settings" element={<SettingsPage />} />
              <Route path="/about" element={<AboutPage />} />
              <Route path="/help" element={<Help />} />
              <Route path="/docs/api" element={<ApiDocs />} />
            </Route>
          </Routes>
        </BrowserRouter>
      </MotionConfig>
    </ErrorBoundary>
  );
}

export default App;
