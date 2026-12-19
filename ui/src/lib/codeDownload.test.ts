import { describe, expect, it } from 'vitest';
import { codeExtension, codeFileName } from './codeDownload';

describe('code block download names', () => {
  const cases: [string, string][] = [
    ['python', 'py'], ['javascript', 'js'], ['js', 'js'], ['typescript', 'ts'], ['ts', 'ts'],
    ['kotlin', 'kt'], ['kt', 'kt'], ['java', 'java'], ['cpp', 'cpp'], ['c++', 'cpp'], ['c', 'c'],
    ['csharp', 'cs'], ['cs', 'cs'], ['html', 'html'], ['css', 'css'], ['json', 'json'],
    ['yaml', 'yaml'], ['yml', 'yaml'], ['bash', 'sh'], ['sh', 'sh'], ['shell', 'sh'],
    ['powershell', 'ps1'], ['ps1', 'ps1'], ['sql', 'sql'], ['markdown', 'md'], ['md', 'md'],
    ['rust', 'rs'], ['rs', 'rs'], ['go', 'go'], ['xml', 'xml'],
  ];
  it.each(cases)('%s -> .%s', (lang, ext) => {
    expect(codeExtension(lang)).toBe(ext);
    expect(codeFileName(lang)).toBe('code.' + ext);
  });
  it('ignores case and spaces', () => {
    expect(codeFileName(' Python ')).toBe('code.py');
  });
  it('falls back to txt for an unknown or missing language', () => {
    expect(codeFileName('brainfuck')).toBe('code.txt');
    expect(codeFileName('')).toBe('code.txt');
  });
});
