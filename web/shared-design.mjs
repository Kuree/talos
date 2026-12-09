export const DEFAULTS = {
  stage: 'run',
  std: '1800-2023',
  opt: '-O3',
  tier: 'native',
  scheduler: 'auto',
  specialization: 'auto',
  coverage: 'off',
  top: '',
  timescale: '',
  defines: '',
  extra: '',
};

export const SHARE_API = '/api/shares';
export const SHARE_ID_LENGTH = 12;
export const SHARE_ID = new RegExp(`^[A-Za-z0-9_-]{${SHARE_ID_LENGTH}}$`);
export const MAX_SHARE_BYTES = 1024 * 1024;

export function validSnapshot(state) {
  return state?.v === 1 && typeof state.source === 'string' &&
    state.options !== null && typeof state.options === 'object' && !Array.isArray(state.options) &&
    Object.entries(state.options).every(([key, value]) =>
      Object.hasOwn(DEFAULTS, key) && typeof value === 'string');
}

let lastShare;

async function createShare(body) {
  const response = await fetch(SHARE_API, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body,
  });
  if (response.status === 413) throw new Error('The design exceeds the 1 MiB sharing limit.');
  if (response.status === 429) throw new Error('Too many share requests. Try again in a minute.');
  if (!response.ok) throw new Error('Could not save the design. Try again.');
  const { id } = await response.json();
  if (typeof id !== 'string' || !SHARE_ID.test(id)) throw new Error('Invalid share response.');
  return id;
}

export async function shareDesign(source, options) {
  const body = JSON.stringify({ v: 1, source, options });
  if (lastShare?.body !== body) {
    const id = createShare(body);
    lastShare = { body, id };
    id.catch(() => { if (lastShare?.id === id) lastShare = undefined; });
  }
  return new URL(`/z/${await lastShare.id}`, window.location.href).href;
}

export async function loadSharedDesign(id) {
  if (!SHARE_ID.test(id)) throw new Error('Invalid share link.');
  const response = await fetch(`${SHARE_API}/${id}`);
  if (response.status === 404) throw new Error('Shared design not found.');
  if (!response.ok) throw new Error('Could not load the shared design. Reload to retry.');
  const state = await response.json();
  if (!validSnapshot(state)) throw new Error('Invalid shared design.');
  const options = { ...DEFAULTS, ...state.options };
  lastShare = { body: JSON.stringify({ v: 1, source: state.source, options }), id };
  return { source: state.source, options };
}
