import { describe, expect, it } from 'vitest';
import { codeFileName } from './codeDownload';

describe('code block download names', () => {
  const cases: [string, string][] = [
    ['py', 'code.py'], ['python', 'code.py'],
    ['html', 'index.html'], ['htm', 'index.html'],
    ['js', 'script.js'], ['javascript', 'script.js'],
    ['ts', 'script.ts'], ['typescript', 'script.ts'],
    ['json', 'data.json'],
    ['ps1', 'script.ps1'], ['powershell', 'script.ps1'],
    ['sh', 'script.sh'], ['bash', 'script.sh'], ['zsh', 'script.sh'],
    ['css', 'styles.css'], ['sql', 'query.sql'],
    ['yaml', 'config.yaml'], ['yml', 'config.yaml'],
    ['xml', 'data.xml'], ['svg', 'image.svg'],
    ['md', 'document.md'], ['markdown', 'document.md'],
    ['cpp', 'main.cpp'], ['c++', 'main.cpp'], ['cc', 'main.cpp'],
    ['c', 'main.c'],
    ['cs', 'Program.cs'], ['csharp', 'Program.cs'],
    ['java', 'Main.java'],
    ['kt', 'Main.kt'], ['kotlin', 'Main.kt'],
    ['rs', 'main.rs'], ['rust', 'main.rs'],
    ['go', 'main.go'],
  ];
  it.each(cases)('%s -> %s', (lang, name) => {
    expect(codeFileName(lang)).toBe(name);
  });
  it('ignores case and spaces', () => {
    expect(codeFileName(' Python ')).toBe('code.py');
    expect(codeFileName('HTML')).toBe('index.html');
  });
  it('falls back to snippet.txt for an unknown or missing language', () => {
    expect(codeFileName('brainfuck')).toBe('snippet.txt');
    expect(codeFileName('')).toBe('snippet.txt');
  });
});
