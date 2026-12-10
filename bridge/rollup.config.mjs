import packageJson from '../package.json' with { type: 'json' };
import { mkdir, readFile, writeFile } from 'fs/promises';
import dts from 'rollup-plugin-dts';
import { join } from 'path';

const outputName = 'index';
const destinations = ['android/src/main/assets/builtin_modules/bridge'];

function generateOutputConfig() {
  const outputConfig = [];

  function generateOutput(outputDest, outputFormat) {
    let ext = 'js';
    switch (outputFormat) {
      case 'cjs':
      case 'commonjs':
        ext = 'cjs';
        break;
      case 'es':
      case 'esm':
      case 'module':
        ext = 'mjs';
        break;
    }

    return {
      file: join(outputDest, 'dist', `${outputName}.${ext}`),
      format: outputFormat,
      sourcemap: 'inline',
      inlineDynamicImports: true,
    };
  }

  for (const destination of destinations) {
    const esmOutput = generateOutput(destination, 'esm');
    const cjsOutput = generateOutput(destination, 'cjs');
    outputConfig.push(esmOutput);
    outputConfig.push(cjsOutput);
  }

  return outputConfig;
}

// Writes the package.json template to each destination with the current version filled in.
function writePackageJson(src, destinations) {
  return {
    name: 'write-package-json',
    async buildEnd() {
      const contents = (await readFile(src, 'utf8')).replace('__VERSION__', packageJson.version);
      for (const destination of destinations) {
        await mkdir(destination, { recursive: true });
        await writeFile(join(destination, 'package.json'), contents);
      }
    },
  };
}

export default [
  {
    input: 'bridge/build/bridge/src/index.js',
    output: generateOutputConfig(),
    external: ['events', 'process', 'worker_threads'],
    plugins: [writePackageJson('bridge/package.module.json', destinations)],
  },
  {
    input: 'bridge/build/bridge/src/index.d.ts',
    output: [
      {
        file: `assets/types/bridge/dist/${outputName}.d.ts`,
        format: 'esm',
      },
    ],
    external: ['events'],
    plugins: [dts(), writePackageJson('bridge/package.types.json', ['assets/types/bridge'])],
  },
];
