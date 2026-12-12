from pathlib import Path
import tempfile
import unittest
from xml.etree import ElementTree as ET
from zipfile import ZipFile
from audit_campaign_content import audit


class CampaignContentTests(unittest.TestCase):
    def fixture(self,path,enemies=2,missing=False,template='turret.xml'):
        root=ET.Element('LevelDescriptors');campaign=ET.SubElement(root,'Campaing')
        with ZipFile(path,'w') as archive:
            for chapter in range(1,11):
                entry=ET.SubElement(campaign,'LevelChapter')
                asset=f'data/2d/sprites/prologues/chapter{chapter}/chapter{chapter}.xml'
                archive.writestr(asset,'<Sprite/>')
                for mission in range(1,6):
                    source=f'mission-{chapter}-{mission}.xml'
                    attrs={'file':source}
                    if mission==1:attrs['campaingPrologue']=asset
                    if chapter==2 and mission==3:attrs['campaingPrologue']='custom.xml'
                    ET.SubElement(entry,'LevelDescriptor',attrs)
                    level=ET.Element('Level')
                    for human in ('Player1','Player2'):ET.SubElement(level,'GameObject',type='Tank',name=human)
                    for enemy in range(enemies):
                        ET.SubElement(level,'GameObject',type='Turret',name=f'Enemy{enemy}',template=template)
                    archive.writestr(source,ET.tostring(level))
            archive.writestr('data/LevelDescriptors.xml',ET.tostring(root))
            archive.writestr('data/2d/sprites/prologues/basicwindow/basicwindow.xml','<Sprite/>')
            archive.writestr('turret.xml','<Turret/>')
            if not missing:archive.writestr('custom.xml','<Sprite/>')

    def test_inventory_preserves_custom_assets_and_does_not_claim_gameplay(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'assets.zip';self.fixture(path)
            result=audit(path)
            self.assertEqual(len(result['missions']),50)
            self.assertEqual(result['max_enemy_controllers'],2)
            self.assertEqual(result['briefing_fallbacks'],39)
            mission=result['missions'][7]
            self.assertEqual(mission['briefing'],'custom.xml')
            self.assertEqual(mission['gameplay'],'unverified')
            self.assertEqual(mission['enemy_types'],{'Turret':2})

    def test_missing_custom_briefing_is_not_hidden_by_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'assets.zip';self.fixture(path,missing=True)
            with self.assertRaisesRegex(ValueError,'custom.xml'):audit(path)

    def test_controller_capacity_includes_turrets(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'assets.zip';self.fixture(path,enemies=13)
            with self.assertRaisesRegex(ValueError,'slots 4..15'):audit(path)

    def test_case_alias_and_unresolved_template_remain_explicit(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'assets.zip';self.fixture(path,template='TURRET.xml')
            result=audit(path)
            self.assertEqual(result['case_aliases'],{'TURRET.xml':'turret.xml'})
            self.assertFalse(result['missions'][0]['unresolved_templates'])
            self.fixture(path,template='missing.xml');result=audit(path)
            self.assertEqual(result['missions'][0]['unresolved_templates'],['missing.xml'])


if __name__=='__main__':unittest.main()
