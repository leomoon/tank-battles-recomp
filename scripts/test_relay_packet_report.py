import tempfile
from pathlib import Path
import unittest
from relay_packet_report import load,match,report

class PacketReport(unittest.TestCase):
    def test_repeated_payload_matches_once_and_never_backwards(self):
        source=[(10,0,2,'ab'),(20,0,2,'ab'),(30,0,3,'cd')]
        target=[(9,1,2,'ab'),(21,1,2,'ab'),(22,1,2,'ab')]
        value=match(source,target)
        self.assertEqual(value['matched'],2)
        self.assertAlmostEqual(value['milliseconds']['mean'],6.5e-6)
    def test_delay_bound_and_unmatched_are_reported(self):
        self.assertEqual(match([(1,0,1,'ab')],[(3000000001,1,1,'ab')])['matched'],0)
        self.assertIsNone(report([],[])['A_to_B']['milliseconds'])
    def test_invalid_metadata_rejected(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'trace';p.write_text('1 4 8 ab\n')
            with self.assertRaises(ValueError):load(p)

    def test_external_delivery_excludes_ambiguous_repeated_payloads(self):
        rows=[(1,1,2,'repeat'),(2,1,2,'repeat'),(3,1,3,'unique')]
        targets=[(10,2,2,'repeat'),(11,2,3,'unique')]
        value=match(rows,targets,True)
        self.assertEqual(value['matched'],1)
        self.assertEqual(value['excluded_nonunique_or_unmatched'],2)
        self.assertEqual(value['milliseconds']['mean'],8e-6)
