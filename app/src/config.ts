// Trailing slashes stripped: a double slash 308-redirects and loses CORS headers.
export const T3K_API = (
  (import.meta.env.VITE_T3K_API_DOMAIN as string | undefined) ?? 'https://www.tone3000.com'
).replace(/\/+$/, '');

export const PUBLISHABLE_KEY = import.meta.env.VITE_PUBLISHABLE_KEY as string;

// Where the OAuth popup returns to. Localhost and 127.0.0.1 are accepted for
// development; deployed sites may need to be listed in TONE3000 settings.
// Keep the base path and drop its trailing slash.
export const REDIRECT_URI =
  (import.meta.env.VITE_REDIRECT_URI as string | undefined) ??
  new URL(import.meta.env.BASE_URL, window.location.href).href.replace(/\/+$/, '');
