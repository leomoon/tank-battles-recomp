"""Check release policy rejection and the tag/manual workflow contract."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import json
import audit_builder
ROOT=Path(__file__).resolve().parents[1]
class ReleasePolicyTests(unittest.TestCase):
    def test_auditor_requires_exact_policy(self):
        for value in (0,1,None,False):
            files=[('package.json',json.dumps({'source_commit':'x','files':{}}).encode()),
                   ('runtime/manifest.json',json.dumps({'build':{'developer_diagnostics':value}}).encode())]
            with tempfile.TemporaryDirectory() as tmp, patch.object(audit_builder,'files_of',return_value=files), patch.object(audit_builder.package_resources,'verify'):
                for required in (0,1):
                    report=audit_builder.audit(Path(tmp),'x',required)
                    self.assertEqual(report['ok'],type(value) is int and value==required,report)
    def test_tag_cannot_select_diagnostics(self):
        workflow=(ROOT/'.github/workflows/standalone-builders.yml').read_text()
        self.assertIn("github.event_name == 'workflow_dispatch' && inputs.developer_diagnostics == true && 'ON' || 'OFF'",workflow)
        self.assertIn("assert expected_policy == 0",workflow)
        self.assertEqual(workflow.count('-DTB_DEVELOPER_DIAGNOSTICS="$TB_DEVELOPER_DIAGNOSTICS"'),2)
        for line in workflow.splitlines():
            if 'scripts/audit_builder.py ' in line:
                self.assertIn('--developer-diagnostics "$TB_DEVELOPER_DIAGNOSTICS"',line)

    def test_published_artifact_names_and_checksums(self):
        import hashlib
        import os
        import subprocess
        import sys
        import textwrap
        workflow=(ROOT/'.github/workflows/standalone-builders.yml').read_text()
        stage=workflow.split('      - name: Combine, name and verify release artifacts\n',1)[1]
        code=textwrap.dedent(stage.split("          python3 - <<'PY'\n",1)[1].split('\n          PY',1)[0])
        sha='0123456789abcdef0123456789abcdef01234567'
        cases=[('refs/tags/v1.3.0','OFF','1.3.0'),
               ('refs/heads/campaign-coop-rework','OFF','dev-0123456789ab'),
               ('refs/heads/campaign-coop-rework','ON','dev-0123456789ab-diagnostic')]
        platforms=[('linux','Builder.AppImage','linux-x86_64.AppImage'),
                   ('windows','Builder.exe','windows-x86_64.exe'),
                   ('macos','Builder-macOS-arm64.zip','macos-arm64.zip')]
        for ref,policy,version in cases:
            with self.subTest(ref=ref,policy=policy), tempfile.TemporaryDirectory() as tmp:
                root=Path(tmp)
                for target,original,_ in platforms:
                    directory=root/'release'/target;directory.mkdir(parents=True)
                    payload=target.encode();(directory/original).write_bytes(payload)
                    record={'source_commit':sha,'toolchain_manifest_sha256':'manifest',
                            'artifacts':[{'name':original,'sha256':hashlib.sha256(payload).hexdigest(),
                                          'runtime_build':{'developer_diagnostics':int(policy=='ON')}}]}
                    (directory/'provenance.json').write_text(json.dumps(record))
                    (directory/f'audit-{target}.json').write_text(json.dumps({'ok':True,'developer_diagnostics':int(policy=='ON')}))
                    (directory/f'NOTICES-{target}.txt').write_text('notice')
                    if target=='macos':(directory/'signing-macos.json').write_text('{}')
                environment={**os.environ,'GITHUB_REF':ref,'GITHUB_SHA':sha,'TB_DEVELOPER_DIAGNOSTICS':policy,
                             'GITHUB_SERVER_URL':'https://github.com','GITHUB_REPOSITORY':'owner/repo','GITHUB_RUN_ID':'123'}
                result=subprocess.run([sys.executable,'-c',code],cwd=root,env=environment,capture_output=True,text=True)
                self.assertEqual(result.returncode,0,result.stderr)
                final=root/'release/final'
                records=json.loads((final/'provenance.json').read_text())['artifacts']
                names=[f'tank-battles-builder-{version}-{suffix}' for _,_,suffix in platforms]
                self.assertEqual([entry['name'] for entry in records],names)
                self.assertEqual(sorted(p.name for p in final.iterdir() if p.suffix in ('.AppImage','.exe','.zip')),sorted(names))
                for line in (final/'SHA256SUMS').read_text().splitlines():
                    digest,name=line.split('  ',1)
                    self.assertEqual(hashlib.sha256((final/name).read_bytes()).hexdigest(),digest)
                publish=workflow.split('      - name: Publish tagged release',1)[1]
                for _,_,suffix in platforms:
                    self.assertIn('tank-battles-builder-*.'+suffix.rsplit('.',1)[1],publish)
