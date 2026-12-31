import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { spawnSync } from 'node:child_process';

const siteDir = path.resolve(import.meta.dirname, '..');
const updateMode = process.argv.includes('--update');

function normalizeNewlines(text) {
  return text.replace(/\r\n/g, '\n');
}

function indentLines(text) {
  return text
    .split('\n')
    .map((line) => `  ${line}`)
    .join('\n');
}

function toPosixRel(absPath) {
  return path.relative(siteDir, absPath).split(path.sep).join('/');
}

function resolvePinoBin() {
  const override = process.env.PINO_BIN;
  if (override) return /[\\/]/.test(override) ? path.resolve(override) : override;

  const native = spawnSync('pino', ['version'], { cwd: siteDir, encoding: 'utf8' });
  if (native.status === 0 && native.stdout.includes('self-host')) return 'pino';

  const build = spawnSync(
    'dotnet',
    ['build', '../pino-csharp-re/Pino.Cli', '-c', 'Debug', '-v', 'q', '--nologo'],
    { cwd: siteDir, encoding: 'utf8' }
  );

  if (build.error) {
    console.error(build.error.message);
    process.exit(1);
  }
  if (build.status !== 0) {
    if (build.stdout) process.stdout.write(build.stdout);
    if (build.stderr) process.stderr.write(build.stderr);
    process.exit(1);
  }

  const exeName = process.platform === 'win32' ? 'pino.exe' : 'pino';
  return path.resolve(siteDir, '../pino-csharp-re/Pino.Cli/bin/Debug/net11.0', exeName);
}

function walkSorted(dir) {
  if (!fs.existsSync(dir)) return [];
  const results = [];
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) {
      results.push(...walkSorted(full));
    } else if (entry.isFile()) {
      results.push(full);
    }
  }
  return results.sort((a, b) => toPosixRel(a).localeCompare(toPosixRel(b)));
}

function withTempProject(blocks, fn) {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'pino-check-'));
  try {
    for (const { file, code } of blocks) {
      // Only ordinary relative Pino paths from the guide's group/file directives.
      if (!/^(?:[\w-]+\/)*[\w-]+\.pino$/.test(file)) throw new Error(`Invalid snippet path: ${file}`);
      const target = path.join(tmpDir, file);
      fs.mkdirSync(path.dirname(target), { recursive: true });
      fs.writeFileSync(target, code, { flag: 'wx' });
    }
    return fn(tmpDir);
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

function fail(label, expected, actual) {
  console.log(`FAIL ${label}`);
  console.log('  expected:');
  console.log(indentLines(expected));
  console.log('  actual:');
  console.log(indentLines(actual));
}

function checkPassSnippet(pinoBin, absPath) {
  const rel = toPosixRel(absPath);
  const checkRes = spawnSync(pinoBin, ['check', absPath], {
    cwd: siteDir,
    encoding: 'utf8',
  });
  if (checkRes.error || checkRes.status !== 0) {
    const actual = normalizeNewlines((checkRes.stdout ?? '') + (checkRes.stderr ?? '')).trimEnd();
    fail(rel, 'exit 0', actual || `exit ${checkRes.status}`);
    return false;
  }

  const outPath = absPath.replace(/\.pino$/, '.out.txt');
  if (fs.existsSync(outPath)) {
    const runRes = spawnSync(pinoBin, ['run', absPath], {
      cwd: siteDir,
      encoding: 'utf8',
    });
    const actual = normalizeNewlines(runRes.stdout ?? '');
    if (runRes.error || runRes.status !== 0) {
      const errOut = normalizeNewlines((runRes.stdout ?? '') + (runRes.stderr ?? '')).trimEnd();
      fail(rel, 'exit 0', errOut || `exit ${runRes.status}`);
      return false;
    }
    const expected = normalizeNewlines(fs.readFileSync(outPath, 'utf8'));
    if (actual !== expected) {
      if (updateMode) {
        fs.writeFileSync(outPath, actual, 'utf8');
        console.log(`updated ${toPosixRel(outPath)}`);
      } else {
        fail(rel, expected.trimEnd(), actual.trimEnd());
        return false;
      }
    }
  }

  console.log(`ok   ${rel}`);
  return true;
}

function checkFailSnippet(pinoBin, absPath, selfHosted) {
  const rel = toPosixRel(absPath);
  const content = fs.readFileSync(absPath, 'utf8');
  const failTxtPath = absPath.replace(/\.fail\.pino$/, '.fail.txt');
  // The native diagnostic is shorter. Keep the legacy transcript and check its error code.
  if (selfHosted && fs.existsSync(failTxtPath)) {
    const expected = fs.readFileSync(failTxtPath, 'utf8').match(/^error\[(PN\d+)\]/m)?.[1];
    if (!expected) throw new Error(`Missing error code in ${toPosixRel(failTxtPath)}`);
    const block = { file: 'main.pino', code: content, label: rel, expected };
    return withTempProject([block], (cwd) => checkDiagnostic(pinoBin, cwd, block));
  }
  const res = withTempProject([{ file: 'main.pino', code: content }], (tmpDir) =>
    spawnSync(pinoBin, ['check', 'main.pino'], {
      cwd: tmpDir,
      encoding: 'utf8',
    })
  );

  if (res.error || res.status === 0) {
    fail(rel, 'non-zero exit', `exit ${res.status ?? 'error'}`);
    return false;
  }

  const actual = normalizeNewlines((res.stdout ?? '') + (res.stderr ?? ''));

  if (!fs.existsSync(failTxtPath)) {
    if (updateMode) {
      fs.writeFileSync(failTxtPath, actual, 'utf8');
      console.log(`updated ${toPosixRel(failTxtPath)}`);
      console.log(`ok   ${rel}`);
      return true;
    }
    fail(rel, `<missing ${toPosixRel(failTxtPath)}>`, actual.trimEnd());
    return false;
  }

  const expected = normalizeNewlines(fs.readFileSync(failTxtPath, 'utf8'));
  if (actual !== expected) {
    if (updateMode) {
      fs.writeFileSync(failTxtPath, actual, 'utf8');
      console.log(`updated ${toPosixRel(failTxtPath)}`);
    } else {
      fail(rel, expected.trimEnd(), actual.trimEnd());
      return false;
    }
  }

  console.log(`ok   ${rel}`);
  return true;
}

function markdownProjects(docFile) {
  const lines = normalizeNewlines(fs.readFileSync(docFile, 'utf8')).split('\n');
  const projects = new Map();
  for (let i = 0; i < lines.length; i++) {
    if (lines[i].trim() !== '```pino') continue;
    const label = `${toPosixRel(docFile)}:${i + 1}`;
    const prev = lines[i - 1]?.trim() ?? '';
    const directive = prev.match(/^<!-- check: (ok|PN\d+)(?: (test|no-run)| group=([\w-]+) file=(\S+))? -->$/);
    if (prev.startsWith('<!-- check:') && !directive) throw new Error(`${label}: invalid check directive`);
    const [, expected = 'ok', mode, group = i, filename] = directive ?? [];
    const file = filename ?? (mode === 'test' ? 'main_test.pino' : 'main.pino');
    const start = ++i;
    while (i < lines.length && lines[i].trim() !== '```') i++;
    if (i === lines.length) throw new Error(`${label}: unclosed Pino fence`);
    if (!projects.has(group)) projects.set(group, []);
    projects.get(group).push({ label, expected, file, code: lines.slice(start, i).join('\n') + '\n' });
  }
  return projects.values();
}

function checkDiagnostic(pinoBin, cwd, { label, expected, file }) {
  const res = spawnSync(pinoBin, ['check', '--json', file], { cwd, encoding: 'utf8' });
  // Match actual error codes only. Many negative examples repeat the code in a comment.
  let passed = expected === 'ok' && res.status === 0;
  if (expected !== 'ok' && res.status === 1) {
    const { diagnostics } = JSON.parse(res.stdout);
    passed = diagnostics.some((d) => d.severity === 'error' && d.code === expected);
  }
  if (passed) console.log(`ok   ${label} (${expected})`);
  else fail(label, expected, res.error?.message || res.stderr || res.stdout || `exit ${res.status}`);
  return passed;
}

function main() {
  const pinoBin = resolvePinoBin();
  const version = spawnSync(pinoBin, ['version'], { encoding: 'utf8' });
  const banner = version.stdout?.trim() ?? '';
  const selfHosted = banner.includes('self-host');
  if (version.status !== 0 || (!selfHosted && banner !== 'pino 0.5.0')) {
    fail(pinoBin, 'self-host or pino 0.5.0', version.error?.message || version.stderr || banner);
    process.exit(1);
  }
  console.log(`Checking examples with ${banner}`);
  let total = 0;
  let failures = 0;

  const snippetFiles = walkSorted(path.join(siteDir, 'src', 'snippets')).filter((f) =>
    f.endsWith('.pino')
  );

  for (const file of snippetFiles) {
    total++;
    const passed = file.endsWith('.fail.pino')
      ? checkFailSnippet(pinoBin, file, selfHosted)
      : checkPassSnippet(pinoBin, file);
    if (!passed) failures++;
  }

  const docFiles = [
    path.resolve(siteDir, '../README.md'),
    ...walkSorted(path.resolve(siteDir, '../docs/guide')),
    ...walkSorted(path.join(siteDir, 'src')),
  ].filter((f) => f.endsWith('.md') || f.endsWith('.mdx'));

  for (const docFile of docFiles) {
    for (const project of markdownProjects(docFile)) {
      withTempProject(project, (cwd) => {
        for (const block of project) {
          total++;
          if (!checkDiagnostic(pinoBin, cwd, block)) failures++;
        }
      });
    }
  }

  console.log(`checked ${total} snippet(s), ${failures} failure(s)`);
  process.exit(failures > 0 ? 1 : 0);
}

main();
