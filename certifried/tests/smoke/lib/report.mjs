const REPO = 'xXDeath420Xx/certifried-studio-app';
const TAG = /^v\d+\.\d+\.\d+(?:[-+][0-9A-Za-z.-]+)?$/;

export function parseArgs(argv) {
  const out = { packageDir: null, attachTo: null, veyraProducer: null };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--package') {
      out.packageDir = argv[++i];
      if (!out.packageDir) throw new Error('--package needs a path');
    } else if (a === '--attach-to-release') {
      out.attachTo = argv[++i];
      if (!out.attachTo || !TAG.test(out.attachTo)) throw new Error('--attach-to-release needs a tag like vX.Y.Z');
    } else if (a === '--veyra-producer') {
      // Task 5.4: the test producer exe (built with the plugin tests), for the veyra-source check.
      out.veyraProducer = argv[++i];
      if (!out.veyraProducer) throw new Error('--veyra-producer needs a path');
    } else if (a === '--scratch') {
      // no-op alias: the run is always on a scratch copy
    } else {
      throw new Error(`unknown argument: ${a}`);
    }
  }
  if (!out.packageDir) throw new Error('--package <dir> is required');
  return out;
}

// checks: [{name, pass, detail?}]. Details go to a separate list so the PASS/FAIL lines stay machine-readable.
export function formatReport(checks) {
  const lines = checks.map((c) => `${c.pass ? 'PASS' : 'FAIL'} ${c.name}`);
  const ok = checks.length > 0 && checks.every((c) => c.pass);
  lines.push(`RESULT ${ok ? 'PASS' : 'FAIL'}`);
  const details = checks.filter((c) => !c.pass && c.detail).map((c) => `${c.name}: ${c.detail}`);
  return { lines, ok, details };
}

// Text of smoke-<version>.txt: the PASS/FAIL lines, then which build was tested.
export function smokeFileText(lines, { version, exeSha256 }) {
  return [...lines, `version ${version}`, `sha256 certifried-studio.exe ${exeSha256}`].join('\n') + '\n';
}

export function attachCommand(tag, dir) {
  const version = tag.replace(/^v/, '');
  const file = `${dir}/smoke-${version}.txt`;
  return { file, args: ['release', 'upload', tag, file, '--clobber', '-R', REPO] };
}
