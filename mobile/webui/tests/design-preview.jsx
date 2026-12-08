// Test-only appearance harness: production follows the OS and has no theme override.
// Load the actual dark/reduced-motion CSS rules, not another theme implementation.
const params = new URLSearchParams(location.search);
if (params.get('preview') !== '1') throw new Error('Design checks require explicit sample mode');
const css = (await import('../src/styles.css?inline')).default;
await import('../src/main.jsx');
const source = new CSSStyleSheet(); source.replaceSync(css);
const rules = [...source.cssRules].filter(rule => rule.conditionText?.includes('prefers-color-scheme: dark') && params.get('theme') === 'dark'
  || rule.conditionText?.includes('prefers-reduced-motion') && params.has('reduce'));
const override = document.createElement('style');
override.textContent = rules.flatMap(rule => [...rule.cssRules].map(item => item.cssText)).join('\n')
  + (params.get('text') === '200' ? '\n:root { font-size: 32px !important; }' : '');
document.head.append(override);
