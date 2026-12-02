import React from 'react';
import {createRoot} from 'react-dom/client';
import App from './App.tsx';
import './index.css';

interface ErrorBoundaryState {
  error: Error | null;
}

class ErrorBoundary extends React.Component<{children: React.ReactNode}, ErrorBoundaryState> {
  constructor(props: {children: React.ReactNode}) {
    super(props);
    this.state = {error: null};
  }

  static getDerivedStateFromError(error: Error): ErrorBoundaryState {
    return {error};
  }

  render() {
    if (this.state.error) {
      return (
        <div className="min-h-screen bg-[#060913] text-slate-100 flex items-center justify-center p-6">
          <div className="max-w-lg w-full bg-[#0B1120] border border-rose-500/40 rounded-lg p-6 space-y-3">
            <h1 className="text-lg font-bold text-rose-400">Dashboard Render Error</h1>
            <p className="text-sm text-slate-300">{this.state.error.message}</p>
            <button
              type="button"
              onClick={() => window.location.reload()}
              className="px-4 py-2 text-xs font-semibold bg-sky-400 text-slate-950 rounded-md hover:bg-sky-300 cursor-pointer"
            >
              Reload Dashboard
            </button>
          </div>
        </div>
      );
    }
    return this.props.children;
  }
}

const rootEl = document.getElementById('root');

function renderFatalFallback(message: string) {
  if (!rootEl) return;
  const fallbackEl = document.getElementById('root-boot-fallback');
  if (!fallbackEl && rootEl.childElementCount > 0) return;
  rootEl.innerHTML = '';
  const wrapper = document.createElement('div');
  wrapper.style.cssText =
    'min-height:100vh;background:#060913;color:#f1f5f9;display:flex;align-items:center;justify-content:center;padding:24px;font-family:system-ui,sans-serif;';
  const card = document.createElement('div');
  card.style.cssText =
    'max-width:520px;width:100%;background:#0B1120;border:1px solid rgba(244,63,94,0.4);border-radius:8px;padding:24px;';
  const title = document.createElement('h1');
  title.style.cssText = 'margin:0 0 8px 0;font-size:18px;color:#fb7185;';
  title.textContent = 'Dashboard Load Error';
  const body = document.createElement('p');
  body.style.cssText = 'margin:0 0 16px 0;font-size:14px;color:#cbd5e1;word-break:break-word;';
  body.textContent = message;
  const btn = document.createElement('button');
  btn.type = 'button';
  btn.textContent = 'Reload Dashboard';
  btn.style.cssText =
    'padding:8px 16px;font-size:12px;font-weight:600;background:#38bdf8;color:#020617;border:none;border-radius:6px;cursor:pointer;';
  btn.onclick = () => window.location.reload();
  card.appendChild(title);
  card.appendChild(body);
  card.appendChild(btn);
  wrapper.appendChild(card);
  rootEl.appendChild(wrapper);
}

window.addEventListener('error', (event) => {
  if (event.error instanceof Error) {
    renderFatalFallback(event.error.message);
  } else if (event.message) {
    renderFatalFallback(event.message);
  }
});

window.addEventListener('unhandledrejection', (event) => {
  const reason = event.reason instanceof Error ? event.reason.message : String(event.reason);
  renderFatalFallback(reason);
});

declare global {
  interface Window {
    __AUTO_BIN_MOUNTED__?: boolean;
    __AUTO_BIN_WATCHDOG__?: number;
  }
}

if (window.__AUTO_BIN_WATCHDOG__) {
  window.clearTimeout(window.__AUTO_BIN_WATCHDOG__);
}

if (rootEl) {
  try {
    createRoot(rootEl).render(
      <ErrorBoundary>
        <App />
      </ErrorBoundary>
    );
    window.__AUTO_BIN_MOUNTED__ = true;
  } catch (err) {
    renderFatalFallback(err instanceof Error ? err.message : String(err));
  }
}
