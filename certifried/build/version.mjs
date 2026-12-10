#!/usr/bin/env node
// Version scheme: <upstream tag>-cf.<commits since that tag>, e.g. 33.0.3-cf.4.
//   node certifried/build/version.mjs   prints the version for the current checkout
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

export function computeVersion({ upstreamTag, commitsSince }) {
  if (typeof upstreamTag !== 'string' || !/^\d+\.\d+\.\d+$/.test(upstreamTag)) throw new Error(`bad upstream tag: ${upstreamTag}`);
  if (!Number.isInteger(commitsSince) || commitsSince < 0) throw new Error(`bad commit count: ${commitsSince}`);
  return `${upstreamTag}-cf.${commitsSince}`;
}

const git = (args, cwd) => execFileSync('git', args, { cwd, encoding: 'utf8' }).trim();

export function gitVersionInfo(cwd) {
  if (!cwd) throw new Error('gitVersionInfo needs the repo directory');
  const upstreamTag = git(['describe', '--tags', '--abbrev=0', '--match', '[0-9]*.[0-9]*.[0-9]*'], cwd);
  const commitsSince = Number(git(['rev-list', '--count', `${upstreamTag}..HEAD`], cwd));
  return { upstreamTag, commitsSince };
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) {
  try {
    console.log(computeVersion(gitVersionInfo(process.cwd())));
  } catch (e) {
    console.error(`version: ${e.message}`);
    process.exit(2);
  }
}
