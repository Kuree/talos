// Snapshots live outside releases/ so a deployment or rollback keeps links valid.
import { DEFAULTS, MAX_SHARE_BYTES, SHARE_API, SHARE_ID, SHARE_ID_LENGTH, validSnapshot } from '../../web/shared-design.mjs';

function shareResponse(id, status) {
  return Response.json({ id }, { status, headers: { 'Cache-Control': 'no-store' } });
}

async function create(request, env) {
  const origin = request.headers.get('Origin');
  if (origin && origin !== new URL(request.url).origin) return new Response(null, { status: 403 });
  if (request.headers.get('Content-Type')?.split(';')[0].trim().toLowerCase() !== 'application/json') {
    return new Response(null, { status: 415 });
  }
  if (Number(request.headers.get('Content-Length')) > MAX_SHARE_BYTES) {
    return new Response(null, { status: 413 });
  }
  const { success } = await env.SHARE_LIMITER.limit({
    key: request.headers.get('CF-Connecting-IP') ?? 'local',
  });
  if (!success) return new Response(null, { status: 429, headers: { 'Retry-After': '60' } });

  // Count streamed bytes too. Requests need not declare a Content-Length.
  const reader = request.body?.getReader();
  if (!reader) return new Response(null, { status: 400 });
  let size = 0;
  let json = '';
  const decoder = new TextDecoder('utf-8', { fatal: true });
  let state;
  try {
    for (;;) {
      const { value, done } = await reader.read();
      if (done) break;
      size += value.length;
      if (size > MAX_SHARE_BYTES) {
        await reader.cancel();
        return new Response(null, { status: 413 });
      }
      json += decoder.decode(value, { stream: true });
    }
    state = JSON.parse(json + decoder.decode());
  } catch {
    return new Response(null, { status: 400 });
  }
  if (!validSnapshot(state)) return new Response(null, { status: 400 });

  const options = { ...DEFAULTS, ...state.options };
  const body = JSON.stringify({ v: 1, source: state.source, options });
  const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(body)));
  const digest = btoa(String.fromCharCode(...hash)).replace(/\+/g, '-').replace(/\//g, '_');

  // Use successive 72-bit slices only if a different snapshot occupies the key.
  for (let offset = 0; offset + SHARE_ID_LENGTH <= digest.length; offset += SHARE_ID_LENGTH) {
    const id = digest.slice(offset, offset + SHARE_ID_LENGTH);
    const key = `shares/v1/${id}.json`;
    let existing = await env.SITES.head(key);
    if (!existing) {
      try {
        const created = await env.SITES.put(key, body, {
          onlyIf: new Headers({ 'If-None-Match': '*' }),
          httpMetadata: { contentType: 'application/json' },
          customMetadata: { digest },
        });
        if (created) return shareResponse(id, 201);
      } catch (error) {
        // Concurrent writes to one R2 key may also be throttled. Check
        // whether the other writer committed before asking the client to retry.
        console.warn('Snapshot write failed', error);
      }
      existing = await env.SITES.head(key);
      if (!existing) return new Response(null, { status: 503, headers: { 'Retry-After': '1' } });
    }
    if (existing.customMetadata?.digest === digest) return shareResponse(id, 200);
  }
  return new Response(null, { status: 503 });
}

export async function handleShare(request, env, path) {
  if (path === SHARE_API) {
    return request.method === 'POST' ? create(request, env)
      : new Response(null, { status: 405, headers: { Allow: 'POST' } });
  }
  const id = path.slice(SHARE_API.length + 1);
  if (!SHARE_ID.test(id)) return new Response(null, { status: 404 });
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return new Response(null, { status: 405, headers: { Allow: 'GET, HEAD' } });
  }
  const key = `shares/v1/${id}.json`;
  const object = request.method === 'HEAD' ? await env.SITES.head(key) : await env.SITES.get(key);
  if (!object) return new Response(null, { status: 404, headers: { 'Cache-Control': 'no-store' } });
  return new Response(object.body, { headers: {
    'Content-Type': 'application/json',
    'X-Content-Type-Options': 'nosniff',
    'Cache-Control': 'public, max-age=31536000, immutable',
  } });
}
