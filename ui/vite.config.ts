import { defineConfig } from 'vitest/config';
import { svelte } from '@sveltejs/vite-plugin-svelte';
import { mockServer } from './mock/server';
import type { Plugin } from 'vite';

// The engine server this UI talks to during development (`bmoe-server --port 8765`).
const server = 'http://127.0.0.1:8765';

// `--mode mock` (npm run dev:mock): answer the API from mock/server.ts, with no engine running.
// Lets /remote load the same PDF reader as the main UI, only when a PDF is attached.
function remotePdfManifest(): Plugin {
  return {
    name: 'remote-pdf-manifest',
    apply: 'build',
    generateBundle(_options, bundle) {
      let library = '';
      let worker = '';
      for (const file of Object.values(bundle)) {
        const facade = file.type === 'chunk' ? (file.facadeModuleId ?? '').replace(/\\/g, '/') : '';
        if (facade.includes('/pdfjs-dist/')) library = file.fileName;
        if (file.type === 'asset' && /(^|\/)pdf\.worker\.min[-.].*\.mjs$/.test(file.fileName)) worker = file.fileName;
      }
      if (library && worker) {
        this.emitFile({ type: 'asset', fileName: 'remote-pdf.json', source: JSON.stringify({ library: '/' + library, worker: '/' + worker }) });
      }
    },
  };
}

export default defineConfig(({ mode }) => ({
  plugins: [svelte(), remotePdfManifest(), ...(mode === 'mock' ? [mockServer()] : [])],
  // Relative asset paths: the server serves `dist/` as plain static files from any mount point.
  base: './',
  build: {
    outDir: 'dist',
    emptyOutDir: true,
  },
  // The server refuses state-changing requests from any origin but its own (a page on another
  // site must not drive the engine), so the dev proxy presents the server's origin.
  server: {
    proxy:
      mode === 'mock'
        ? undefined
        : {
            '/api': { target: server, changeOrigin: true, headers: { origin: server } },
            '/v1': { target: server, changeOrigin: true, headers: { origin: server } },
          },
  },
  test: {
    include: ['src/**/*.test.ts'],
    environment: 'node',
    // The contrast test reads the palettes as text (`palettes.css?raw`): CSS is not
    // emptied for it.
    css: { include: [/palettes\.css/] },
  },
}));
