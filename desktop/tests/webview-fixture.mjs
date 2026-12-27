import { fileURLToPath } from 'node:url';

// Exercise the same WebView2 message contract as the embedded renderer.
// Only the OS service that answers requests is supplied by each test.
export const desktopOrigin = 'http://tauri.localhost/';
export async function mockWebView(page) {
  await page.route(desktopOrigin + '**', async route => {
    const { pathname: path, search } = new URL(route.request().url());
    if (process.env.USBLINK_TEST_URL) {
      const entry = new URL(process.env.USBLINK_TEST_URL);
      entry.pathname = path;
      if (search) entry.search = search;
      return route.fulfill({ response: await route.fetch({ url: entry.href }) });
    }
    if (!/^\/(?:index\.html|assets\/[\w.-]+)?$/.test(path)) return route.fulfill({ status: 404 });
    const file = path === '/' ? 'index.html' : path.slice(1);
    await route.fulfill({ path: fileURLToPath(new URL('../dist/' + file, import.meta.url)) });
  });
  await page.addInitScript(() => {
    const listeners = new Set();
    window.chrome ??= {};
    window.chrome.webview = {
      addEventListener(type, callback) { if (type === 'message') listeners.add(callback); },
      async postMessage({ id, command, args }) {
        const data = { id };
        try { data.result = await window.mockDesktop.invoke(command, structuredClone(args)); }
        catch (error) { data.error = String(error); }
        for (const receive of listeners) receive({ data: structuredClone(data) });
      },
    };
  });
}
