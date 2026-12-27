import { existsSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// Both products use this lockfile. Do not replace an existing developer install.
const root = new URL('../', import.meta.url);
if (!existsSync(new URL('node_modules/', root))) {
  console.log('首次构建，正在按 package-lock.json 安装前端依赖…');
  const npm = process.env.npm_execpath;
  if (!npm) throw new Error('请通过 npm run desktop:build 或 npm run mobile:build 启动构建。');
  const result = spawnSync(process.execPath, [npm, 'ci', '--no-fund', '--no-audit'], {
    cwd: fileURLToPath(root), stdio: 'inherit',
  });
  if (result.error) throw result.error;
  if (result.status !== 0) process.exit(result.status ?? 1);
}
if (!existsSync(new URL('node_modules/vite/bin/vite.js', root))) {
  throw new Error('本地 node_modules 不完整，请在仓库根目录运行 npm ci 修复。');
}
