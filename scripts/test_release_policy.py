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
