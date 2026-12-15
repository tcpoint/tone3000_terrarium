// The OAuth popup returns to this app URL. Relay its code to the editor and close.
// BroadcastChannel covers browsers that clear window.opener during login.
export function relayTone3000Callback(): void {
  if (!(window.opener || sessionStorage.getItem('t3k_popup_mode') === '1')) return;
  const query = new URLSearchParams(window.location.search);
  if (!query.has('code') && !query.has('error') && !query.has('canceled')) return;
  const message = {
    type: 't3k_oauth_callback',
    code: query.get('code'),
    state: query.get('state'),
    error: query.get('error'),
    tone_id: query.get('tone_id'),
    canceled: query.get('canceled') === 'true',
  };
  if (window.opener) window.opener.postMessage(message, window.location.origin);
  else {
    const channel = new BroadcastChannel('t3k_oauth');
    channel.postMessage(message);
    channel.close();
  }
  window.close();
}
