// SPDX-License-Identifier: MPL-2.0
import { spawn, spawnSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const neoUiDir = path.resolve(__dirname, '..');
const repoRoot = path.resolve(neoUiDir, '..');
const devUrl = process.env.LUNA_NEO_DEV_URL || 'http://localhost:9000';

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

function probeUrl(url) {
  return new Promise((resolve) => {
    const req = http.get(url, (res) => {
      res.resume();
      resolve(res.statusCode !== undefined && res.statusCode < 500);
    });
    req.on('error', () => resolve(false));
    req.setTimeout(1000, () => {
      req.destroy();
      resolve(false);
    });
  });
}

async function waitForDevServer(url, timeoutMs = 45000) {
  const start = Date.now();
  while (Date.now() - start < timeoutMs) {
    if (await probeUrl(url)) return true;
    await new Promise((r) => setTimeout(r, 400));
  }
  return false;
}

async function main() {
  const exe = prepareLauncherExe();

  let devServer = null;
  if (!(await probeUrl(devUrl))) {
    console.log(`[dev:launcher] Starting Quasar dev server at ${devUrl}...`);
    devServer = spawn(process.platform === 'win32' ? 'pnpm.cmd' : 'pnpm', ['dev'], {
      cwd: neoUiDir,
      stdio: 'inherit',
      shell: process.platform === 'win32',
    });
    const ready = await waitForDevServer(devUrl);
    if (!ready) {
      console.error(`[dev:launcher] Timed out waiting for ${devUrl}`);
      devServer.kill();
      process.exit(1);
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
  const app = spawn(exe, process.argv.slice(2), {
    cwd: cli ? path.dirname(cli) : path.dirname(exe),
    stdio: 'inherit',
    env: {
      ...process.env,
      ...(cli ? { LUNA_LAUNCHER_CLI: cli } : {}),
      LUNA_NEO_DEV_URL: devUrl,
      LUNA_NEO_DEVTOOLS: process.env.LUNA_NEO_DEVTOOLS ?? '1',
    },
  });

  app.on('exit', (code) => {
    if (devServer) devServer.kill();
    process.exit(code ?? 0);
  });
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
