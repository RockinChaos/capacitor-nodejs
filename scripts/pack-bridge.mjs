import { existsSync, readFileSync, renameSync, rmSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const rootDir = join(dirname(fileURLToPath(import.meta.url)), '..');
const typesDir = join(rootDir, 'assets', 'types');
const packageJson = JSON.parse(readFileSync(join(typesDir, 'bridge', 'package.json'), 'utf8'));
const archiveName = `${packageJson.name.replace(/^@/, '').replaceAll('/', '-')}-${packageJson.version}.tgz`;
const archivePath = join(typesDir, archiveName);
const bridgePath = join(typesDir, 'bridge.tgz');

if (!existsSync(archivePath)) throw new Error(`No ${archiveName} archive found.`);

rmSync(bridgePath, { force: true });
renameSync(archivePath, bridgePath);
