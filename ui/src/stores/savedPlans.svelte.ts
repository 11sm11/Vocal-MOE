import { request } from '../lib/api';

export interface SavedPlans {
  plans: string[];
  models: Record<string, string>;
}

function key(path: string): string {
  return /^[A-Za-z]:[\\/]/.test(path) || path.startsWith('\\\\') ? path.replace(/\\/g, '/') : path;
}

export function selectedSavedPlan(data: SavedPlans, model: string): string {
  if (Object.prototype.hasOwnProperty.call(data.models, model)) return data.models[model];
  const k = key(model);
  return Object.prototype.hasOwnProperty.call(data.models, k) ? data.models[k] : '';
}

class SavedPlansStore {
  data = $state<SavedPlans>({ plans: [], models: {} });

  async refresh(): Promise<void> {
    this.data = await request<SavedPlans>('GET', 'api/saved-plans');
  }

  async save(name: string, model: string, overwrite: boolean): Promise<void> {
    this.data = await request<SavedPlans>('POST', 'api/saved-plans', { name, model, overwrite });
  }

  async select(model: string, plan: string): Promise<void> {
    this.data = await request<SavedPlans>('POST', 'api/saved-plans/select', { model, plan });
  }

  async remove(name: string): Promise<void> {
    this.data = await request<SavedPlans>('POST', 'api/saved-plans/delete', { name });
  }
}

export const savedPlans = new SavedPlansStore();
