// A code block saved as a file: the extension comes from the language the model named on the fence.
// Saved through lib/save (a blob and a download link), which the desktop app's WebView2 saves like
// the engine log and the metrics records it already saves that way.

const EXTENSIONS: Record<string, string> = {
  python: 'py',
  py: 'py',
  javascript: 'js',
  js: 'js',
  typescript: 'ts',
  ts: 'ts',
  kotlin: 'kt',
  kt: 'kt',
  java: 'java',
  cpp: 'cpp',
  'c++': 'cpp',
  cxx: 'cpp',
  c: 'c',
  csharp: 'cs',
  cs: 'cs',
  'c#': 'cs',
  html: 'html',
  css: 'css',
  json: 'json',
  yaml: 'yaml',
  yml: 'yaml',
  bash: 'sh',
  sh: 'sh',
  shell: 'sh',
  powershell: 'ps1',
  ps1: 'ps1',
  sql: 'sql',
  markdown: 'md',
  md: 'md',
  rust: 'rs',
  rs: 'rs',
  go: 'go',
  xml: 'xml',
};

/** The file extension (without the dot) for a fenced language tag; txt when it names none known. */
export function codeExtension(language: string): string {
  const key = language.trim().toLowerCase();
  return EXTENSIONS[key] ?? 'txt';
}

/** The name a code block is saved under: code.<extension for its language>. */
export function codeFileName(language: string): string {
  return 'code.' + codeExtension(language);
}
