// A code block saved as a file: the extension comes from the language the model named on the fence.
// Saved through lib/save (a blob and a download link), which the desktop app's WebView2 saves like
// the engine log and the metrics records it already saves that way.

// The name a block is saved under, by the language the model named on the fence.
const FILE_NAMES: Record<string, string> = {
  py: 'code.py',
  python: 'code.py',
  html: 'index.html',
  htm: 'index.html',
  js: 'script.js',
  javascript: 'script.js',
  ts: 'script.ts',
  typescript: 'script.ts',
  json: 'data.json',
  ps1: 'script.ps1',
  powershell: 'script.ps1',
  sh: 'script.sh',
  bash: 'script.sh',
  zsh: 'script.sh',
  shell: 'script.sh',
  css: 'styles.css',
  sql: 'query.sql',
  yaml: 'config.yaml',
  yml: 'config.yaml',
  xml: 'data.xml',
  svg: 'image.svg',
  md: 'document.md',
  markdown: 'document.md',
  cpp: 'main.cpp',
  'c++': 'main.cpp',
  cc: 'main.cpp',
  cxx: 'main.cpp',
  c: 'main.c',
  cs: 'Program.cs',
  csharp: 'Program.cs',
  'c#': 'Program.cs',
  java: 'Main.java',
  kt: 'Main.kt',
  kotlin: 'Main.kt',
  rs: 'main.rs',
  rust: 'main.rs',
  go: 'main.go',
};

/** The name a code block is saved under for its fenced language tag; snippet.txt when it names none known. */
export function codeFileName(language: string): string {
  const key = language.trim().toLowerCase();
  return FILE_NAMES[key] ?? 'snippet.txt';
}
