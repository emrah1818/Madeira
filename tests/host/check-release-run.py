"""Offline release dry run. No network, tags, or publishing."""
from pathlib import Path
import io
import json
import plistlib
import runpy
import unittest
import zipfile
from unittest.mock import patch

mod = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build/release-run.py'))
repo = 'example/Madeira'
run = dict(id=17, head_sha='abc', head_branch='main', head_repository={'full_name': repo},
           path='.github/workflows/build.yml', event='push', status='completed', conclusion='success')


def choose(*runs, requested=None):
    return mod['choose'](runs, repo, 'build.yml', 'main', 'abc', {'push', 'workflow_dispatch'}, requested)


class ReleaseTest(unittest.TestCase):
    def test_wrong_source(self):
        for diff in [dict(head_sha='old'), dict(head_branch='pr'), dict(event='pull_request'),
                     dict(path='other'), dict(head_repository={'full_name': 'fork'})]:
            self.assertIsNone(choose(dict(run, **diff)))
        with self.assertRaises(ValueError):
            choose(run, requested='18')

    def test_no_fallback(self):
        self.assertIsNone(choose(run, dict(run, id=18, status='in_progress')))
        for conclusion in ['cancelled', 'failure', 'timed_out', 'skipped']:
            with self.assertRaises(ValueError):
                choose(run, dict(run, id=18, conclusion=conclusion))

    def test_wait(self):
        responses = iter([[], [dict(run, head_sha='old')], [dict(run, status='queued')], [run]])
        with patch.dict(mod['wait'].__globals__, api=lambda _: {'workflow_runs': next(responses)}), patch('time.sleep'):
            self.assertEqual(mod['wait'](repo, 'main', 'abc', False, None), 17)

    def test_draft_waits_for_both_checks(self):
        def review(i, workflow, event):
            return dict(run, id=i, path='.github/workflows/' + workflow,
                        head_branch='port-209', event=event)
        build = review(21, 'build.yml', 'workflow_dispatch')
        linux = review(22, 'verify-209.yml', 'push')
        mac = review(23, 'verify-209-macos.yml', 'push')
        responses = iter([[build, linux], [build, linux, mac]])
        with patch.dict(mod['wait'].__globals__, api=lambda _: {'workflow_runs': next(responses)}), patch('time.sleep') as sleep:
            self.assertEqual(mod['wait'](repo, 'port-209', 'abc', True, None), 21)
            sleep.assert_called_once()
        with patch.dict(mod['wait'].__globals__, api=lambda _: {'workflow_runs': [build, linux, dict(mac, conclusion='failure')]}):
            with self.assertRaises(ValueError):
                mod['wait'](repo, 'port-209', 'abc', True, None)

    def test_ipa(self):
        for bundle, tree, ok in [('com.willfaust.madeora', 'abc', True), ('other', 'abc', False),
                                 ('com.willfaust.madeora', 'old', False)]:
            data = io.BytesIO()
            prefix = 'Payload/Madeira.app/'
            with zipfile.ZipFile(data, 'w') as archive:
                archive.writestr(prefix+'Info.plist', plistlib.dumps(dict(
                    CFBundleIdentifier=bundle, CFBundleShortVersionString='0.2.209', CFBundleVersion='210')))
                for helper in ('MadeiraMemoryHost', 'MadeiraJITHelper'):
                    archive.writestr(prefix+f'PlugIns/{helper}.appex/Info.plist', plistlib.dumps(dict(
                        CFBundleShortVersionString='0.2.209', CFBundleVersion='210')))
                archive.writestr(prefix+'runtime-build.json', json.dumps({'tree': tree}))
            if ok:
                self.assertEqual(mod['verify_ipa'](data, 'abc', True), 'v0.2.209')
            else:
                with self.assertRaises(ValueError):
                    mod['verify_ipa'](data, 'abc', True)


if __name__ == '__main__':
    unittest.main()
