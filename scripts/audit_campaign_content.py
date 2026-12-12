"""Inspect a local decrypted asset archive without extracting or distributing assets."""
import argparse
from collections import Counter
import json
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZipFile


def audit(path, descriptor='data/LevelDescriptors.xml'):
    with ZipFile(path) as archive:
        names=set(archive.namelist())
        folded={}
        for name in names:folded.setdefault(name.casefold(),[]).append(name)
        aliases={}
        def require(name):
            actual=name
            if name not in names:
                matches=folded.get(name.casefold(),[])
                if len(matches)!=1:raise ValueError('Missing or ambiguous Campaign asset: '+name)
                actual=matches[0];aliases[name]=actual
            info=archive.getinfo(actual)
            if info.file_size>8*1024*1024:raise ValueError('Oversized Campaign XML: '+name)
            return actual
        def read(name):
            return ET.fromstring(archive.read(require(name)))
        chapters=read(descriptor).find('Campaing')
        if chapters is None or len(chapters)!=10:raise ValueError('Expected ten native Campaign chapters')
        missions=[]
        for chapter,entry in enumerate(chapters,1):
            if len(entry)!=5:raise ValueError('Expected five native missions per chapter')
            for mission,level in enumerate(entry,1):
                source=level.get('file')
                if not source:raise ValueError('Missing mission definition')
                root=read(source)
                objects=list(root.iter('GameObject'))
                types=Counter(obj.get('type','unknown') for obj in objects)
                enemies=[obj for obj in objects if obj.get('type') in ('Tank','Turret')
                         and obj.get('name') not in ('Player1','Player2')]
                if len(enemies)>12:raise ValueError('Mission exceeds Campaign slots 4..15: '+source)
                templates=sorted({obj.get('template') for obj in objects if obj.get('template')})
                # Native templates can repeat attributes. Validate references,
                # without pretending a strict XML parser models that grammar.
                unresolved=[]
                for template in templates:
                    try:require(template)
                    except ValueError:unresolved.append(template)
                briefing=level.get('campaingPrologue') or f'data/2d/sprites/prologues/chapter{chapter}/chapter{chapter}.xml'
                background=level.get('campaingPrologueBackground') or 'data/2d/sprites/prologues/basicwindow/basicwindow.xml'
                read(briefing);read(background)
                missions.append(dict(chapter=chapter,mission=mission,file=source,types=dict(sorted(types.items())),
                    enemy_controllers=len(enemies),enemy_types=dict(Counter(obj.get('type') for obj in enemies)),
                    templates=templates,unresolved_templates=unresolved,briefing=briefing,background=background,
                    briefing_fallback=not bool(level.get('campaingPrologue')),
                    background_fallback=not bool(level.get('campaingPrologueBackground')),
                    gameplay='unverified',dynamic_spawning='requires native/runtime audit'))
        return dict(scope='static content inventory, not gameplay acceptance',descriptor=descriptor,
                    missions=missions,max_enemy_controllers=max(m['enemy_controllers'] for m in missions),
                    briefing_fallbacks=sum(m['briefing_fallback'] for m in missions),case_aliases=aliases)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive',type=Path)
    parser.add_argument('--descriptor',default='data/LevelDescriptors.xml')
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    result=audit(args.archive,args.descriptor)
    args.output.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:v for k,v in result.items() if k!='missions'}))


if __name__=='__main__':main()
