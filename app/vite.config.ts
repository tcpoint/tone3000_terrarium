import { defineConfig } from 'vite'
import react from '@vitejs/plugin-react'

// A relative production base lets this fork's static build run under any
// subpath (including GitHub Pages). VITE_BASE can override it for deployment.
export default defineConfig(({ mode }) => ({
  base: process.env.VITE_BASE ?? (mode === 'production' ? './' : '/'),
  plugins: [react()],
  // The player locates its AudioWorklet and wasm via `new URL(..., import.meta.url)`.
  // Pre-bundling would move the module to .vite/deps and break those paths in dev.
  optimizeDeps: { exclude: ['neural-amp-modeler-wasm'] },
  server: { port: 3001 },
  preview: { port: 3001 },
}))
