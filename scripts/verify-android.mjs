import { spawnSync } from 'node:child_process';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const androidDir = join(dirname(fileURLToPath(import.meta.url)), '..', 'android');
const isWindows = process.platform === 'win32';
const command = isWindows ? (process.env.ComSpec ?? 'cmd.exe') : './gradlew';
const args = isWindows
  ? ['/d', '/s', '/c', '.\\gradlew.bat clean build test --no-daemon --console=plain']
  : ['clean', 'build', 'test', '--no-daemon', '--console=plain'];

const result = spawnSync(command, args, {
  cwd: androidDir,
  stdio: 'inherit',
});

if (result.error) throw result.error;

process.exitCode = result.status ?? 1;
