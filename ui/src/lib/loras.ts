// LoRA adapters with their own strengths, in the spelling of --lora-scaled: FNAME:SCALE,...
// The strength follows the last colon, which keeps a Windows drive letter in the path.
export interface LoraEntry {
  path: string;
  scale: number;
}

export const LORA_MIN = -10;
export const LORA_MAX = 10;

export function parseLoras(text: string): LoraEntry[] {
  if (!text) return [];
  const fields: string[] = [];
  let field = '';
  let quoted = false;
  for (let i = 0; i < text.length; ++i) {
    const c = text[i];
    if (c === '"') {
      if (!quoted && field.length > 0) field += c;
      else if (quoted && text[i + 1] === '"') {
        field += '"';
        ++i;
      } else quoted = !quoted;
    } else if (c === ',' && !quoted) {
      fields.push(field);
      field = '';
    } else field += c;
  }
  fields.push(field);
  return fields.map((item) => {
    const colon = item.lastIndexOf(':');
    const drive = colon === 1 && /^[A-Za-z]$/.test(item[0]);
    if (colon < 0 || drive) return { path: item, scale: 1 };
    return { path: item.slice(0, colon), scale: Number(item.slice(colon + 1)) };
  });
}

export function formatLoras(entries: readonly LoraEntry[]): string {
  return entries
    .map((e) => {
      const item = e.path + ':' + String(e.scale);
      return /[,"]/.test(item) ? '"' + item.replace(/"/g, '""') + '"' : item;
    })
    .join(',');
}

export function configuredLoras(values: Readonly<Record<string, boolean | number | string>>): LoraEntry[] {
  const out: LoraEntry[] = [];
  const legacy = String(values['lora'] ?? '');
  if (legacy) out.push({ path: legacy, scale: Number(values['lora-scale'] ?? 1) });
  out.push(...parseLoras(String(values['lora-scaled'] ?? '')));
  return out;
}

/** One write moves any earlier single adapter into the list, so every adapter is edited alike. */
export function loraUpdate(entries: readonly LoraEntry[]): { values: Record<string, string | number> } {
  return { values: { lora: '', 'lora-scale': 1, 'lora-scaled': formatLoras(entries) } };
}

export function loraName(path: string): string {
  return path.split(/[\\/]/).pop() || path;
}
