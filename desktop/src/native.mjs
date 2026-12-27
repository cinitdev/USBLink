// Keep the existing WebView2 origin so an upgrade retains the user's UI preferences.
const channel = typeof window !== "undefined" && window.location.origin === "http://tauri.localhost"
  ? window.chrome?.webview : null;
export const nativeApp = Boolean(channel);

export function createInvoker(webview) {
  const pending = new Map();
  const page = crypto.randomUUID();
  let sequence = 0;
  webview.addEventListener("message", ({ data }) => {
    const request = pending.get(data?.id);
    if (!request) return;
    pending.delete(data.id);
    if (data.error !== undefined) request.reject(data.error);
    else request.resolve(data.result);
  });
  return (command, args = {}) => new Promise((resolve, reject) => {
    const id = page + ":" + ++sequence;
    pending.set(id, { resolve, reject });
    try { webview.postMessage({ id, command, args }); }
    catch (error) { pending.delete(id); reject(error); }
  });
}

export const invoke = nativeApp ? createInvoker(channel) : null;
