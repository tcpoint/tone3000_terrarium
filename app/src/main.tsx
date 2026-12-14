import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import './index.css';
import TerrariumApp from './TerrariumApp.tsx';

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <TerrariumApp />
  </StrictMode>,
);
