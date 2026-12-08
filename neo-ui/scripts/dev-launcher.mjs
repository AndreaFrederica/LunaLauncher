// SPDX-License-Identifier: MPL-2.0
import { fork, spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import { existsSync } from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const neoUiDir = path.resolve(__dirname, '..');
const repoRoot = path.resolve(neoUiDir, '..');
const require = createRequire(import.meta.url);

function prepareLauncherExe() {
  const override = process.env.LUNA_NEO_UI_EXE;
  if (override) {
    const executable = path.resolve(override);
    if (!existsSync(executable)) throw new Error(`LUNA_NEO_UI_EXE does not exist: ${executable}`);
    return executable;
  }
  const build = spawnSync('pixi', ['run', '--locked', 'webui-dev-host'], {
    cwd: repoRoot,
    stdio: 'inherit',
  });
  if (build.error) throw build.error;
  if (build.status !== 0) throw new Error('Could not build the NeoUI development host. Close any running development host and try again.');

  const binary = process.platform === 'win32' ? 'luna-neo-ui.exe' : 'luna-neo-ui';
  const executable = path.join(neoUiDir, 'src-tauri', 'target', 'debug', binary);
  if (!existsSync(executable)) throw new Error(`Could not find the built development host: ${executable}`);
  return executable;
}

function findLauncherCli(exeDir) {
  if (process.env.LUNA_LAUNCHER_CLI && existsSync(process.env.LUNA_LAUNCHER_CLI)) {
    return process.env.LUNA_LAUNCHER_CLI;
  }
  const cli = process.platform === 'win32' ? 'lunalauncher-cli.exe' : 'lunalauncher';
  const besideExe = path.join(exeDir, cli);
  if (existsSync(besideExe)) return besideExe;
  const candidates = [
    path.join(repoRoot, 'install-webui-release', cli),
    path.join(repoRoot, 'install-webui-debug', cli),
    path.join(repoRoot, 'build-meson-debug', 'components-runtime', cli),
  ];
  return candidates.find((candidate) => existsSync(candidate)) || null;
}

async function isNeoDevServer(url) {
  try {
    const response = await fetch(url, { signal: AbortSignal.timeout(1000), redirect: 'error' });
    if (!response.ok || !response.headers.get('content-type')?.includes('text/html')) {
      await response.body?.cancel();
      return false;
    }
    const html = await response.text();
    return html.includes('<title>Luna Neo UI</title>') && html.includes('/@vite/client');
  } catch {
    return false;
  }
}

async function main() {
  const devUrl = new URL(process.env.LUNA_NEO_DEV_URL || 'http://localhost:9000');
  if (devUrl.protocol !== 'http:' || !['localhost', '127.0.0.1', '[::1]'].includes(devUrl.hostname)) {
    throw new Error('LUNA_NEO_DEV_URL must be an HTTP URL on localhost, 127.0.0.1, or [::1].');
  }
  const exe = prepareLauncherExe();

  let devServer = null;
  let app = null;
  process.once('exit', () => {
    app?.kill();
    devServer?.kill();
  });
  process.once('SIGINT', () => process.exit(130));
  process.once('SIGTERM', () => process.exit(143));

  if (!(await isNeoDevServer(devUrl))) {
    console.log(`[dev:launcher] Starting Quasar dev server at ${devUrl}...`);
    devServer = fork(require.resolve('@quasar/app-vite/bin/quasar'), [
      'dev', '--hostname', devUrl.hostname.replace(/^\[|\]$/g, ''), '--port', devUrl.port || '80',
    ], {
      cwd: neoUiDir,
      stdio: ['ignore', 'inherit', 'inherit', 'ipc'],
    });
    const deadline = new AbortController();
    const timeout = setTimeout(() => deadline.abort(new Error(`Timed out waiting for Quasar at ${devUrl}`)), 45000);
    const onExit = (code, signal) => deadline.abort(new Error(`Quasar exited before listening (${code ?? signal})`));
    devServer.once('exit', onExit);
    try {
      const [{ port }] = await once(devServer, 'message', { signal: deadline.signal });
      devUrl.port = String(port);
    } catch (err) {
      throw deadline.signal.reason ?? err;
    } finally {
      clearTimeout(timeout);
      devServer.off('exit', onExit);
    }
  } else {
    console.log(`[dev:launcher] Reusing running dev server at ${devUrl}`);
  }

  const cli = findLauncherCli(path.dirname(exe));
  console.log(`[dev:launcher] Launching ${exe} with LUNA_NEO_DEV_URL=${devUrl}`);
  if (cli) {
    console.log(`[dev:launcher] Using backend CLI: ${cli}`);
  } else {
    console.warn('[dev:launcher] Warning: lunalauncher-cli not found; set LUNA_LAUNCHER_CLI if backend connection fails.');
  }
  app = spawn(exe, process.argv.slice(2), {
    cwd: cli ? path.dirname(cli) : path.dirname(exe),
    stdio: 'inherit',
    env: {
      ...process.env,
      ...(cli ? { LUNA_LAUNCHER_CLI: cli } : {}),
      LUNA_NEO_DEV_URL: devUrl.href,
      LUNA_NEO_DEVTOOLS: process.env.LUNA_NEO_DEVTOOLS ?? '1',
    },
  });

  const [code] = await once(app, 'exit');
  process.exit(code ?? 0);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
