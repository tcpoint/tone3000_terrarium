import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import './index.css';
import TerrariumApp from './TerrariumApp.tsx';
import { relayTone3000Callback } from './tone3000-callback.ts';

relayTone3000Callback();

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <TerrariumApp />
  </StrictMode>,
);
