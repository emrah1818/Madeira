"""Resolve a trusted, successful workflow run and verify the resulting IPA."""
import json
import os
from pathlib import Path
import plistlib
import re
import subprocess
import sys
import time
import zipfile


def api(endpoint):
    repo = os.environ['GITHUB_REPOSITORY']
    return json.loads(subprocess.check_output(['gh', 'api', f'repos/{repo}/{endpoint}']))


def choose(runs, repo, workflow, branch, sha, events, requested=None):
    valid = [r for r in runs if r['head_sha'] == sha and r['head_branch'] == branch
             and r['head_repository']['full_name'] == repo
             and r['path'] == '.github/workflows/' + workflow and r['event'] in events
             and (not requested or str(r['id']) == requested)]
    if not valid:
        if requested:
            raise ValueError('Requested workflow run does not match')
        return None
    run = max(valid, key=lambda r: r['id'])
    if run['status'] != 'completed':
        return None
    if run['conclusion'] != 'success':
        raise ValueError(f"{workflow} run {run['id']} ended with {run['conclusion']}")
    return run['id']


def wait(repo, branch, sha, review, requested):
    pending = {'build.yml': {'workflow_dispatch'} if review else {'push', 'workflow_dispatch'}}
    if review:
        pending.update({'verify-209.yml': {'push'}, 'verify-209-macos.yml': {'push'}})
    deadline = time.monotonic() + 210 * 60
    result = {}
    errors = 0
    while pending and time.monotonic() < deadline:
        try:
            if requested:
                runs = [api(f'actions/runs/{requested}')]
            else:
                runs = api(f'actions/runs?branch={branch}&head_sha={sha}&per_page=100')['workflow_runs']
            for workflow, events in list(pending.items()):
                found = choose(runs, repo, workflow, branch, sha, events, requested)
                if found:
                    print(f'{workflow}: {found} succeeded for {sha}', flush=True)
                    result[workflow] = found
                    del pending[workflow]
            errors = 0
        except subprocess.CalledProcessError:
            errors += 1
            if errors > 3:
                raise
        if pending:
            time.sleep(45)
    if pending:
        raise TimeoutError(f'Missing successful runs: {list(pending)}')
    return result['build.yml']


def verify_ipa(path, tree, review):
    prefix = 'Payload/Madeira.app/'
    with zipfile.ZipFile(path) as archive:
        info = plistlib.loads(archive.read(prefix + 'Info.plist'))
        if info['CFBundleIdentifier'] != 'com.willfaust.madeora':
            raise ValueError('Unexpected bundle identifier')
        if review and info['CFBundleShortVersionString'] != '0.2.209':
            raise ValueError('Unexpected review version')
        if review:
            for name in ('MadeiraJITHelper', 'MadeiraMemoryHost'):
                helper = plistlib.loads(archive.read(prefix + f'PlugIns/{name}.appex/Info.plist'))
                for key in ('CFBundleShortVersionString', 'CFBundleVersion'):
                    if helper[key] != info[key]:
                        raise ValueError(f'{name} has a different {key}')
        if json.loads(archive.read(prefix + 'runtime-build.json'))['tree'] != tree:
            raise ValueError('IPA source tree does not match the selected commit')
        version = info['CFBundleShortVersionString']
        if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+', version):
            raise ValueError('Unsupported marketing version')
        return 'v' + version


if __name__ == '__main__':
    review = os.environ.get('REVIEW') == '1'
    branch = 'port-209' if review else 'main'
    sha = os.environ.get('BUILD_SHA') or os.environ['GITHUB_SHA']
    if api('git/ref/heads/' + branch)['object']['sha'] != sha:
        raise SystemExit('Branch has moved, refusing stale build')
    if sys.argv[1] == 'find':
        number = wait(os.environ['GITHUB_REPOSITORY'], branch, sha, review, os.getenv('REQUESTED_RUN'))
        with open(os.environ['GITHUB_OUTPUT'], 'a') as out:
            print(f'id={number}\nsha={sha}', file=out)
    elif sys.argv[1] == 'verify':
        print(verify_ipa(Path('ipa/Madeira.ipa'), api('git/commits/' + sha)['tree']['sha'], review))
    else:
        raise SystemExit('Expected find or verify')
