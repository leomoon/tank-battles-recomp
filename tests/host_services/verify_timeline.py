"""The control-file trigger must emit the same parsable timeline on both OSes."""
from pathlib import Path
import subprocess
import sys
import tempfile
root=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(root/'scripts'))
from frame_budget import load
diagnostics=len(sys.argv)>2 and sys.argv[2]=='1'
with tempfile.TemporaryDirectory() as directory:
    output=Path(directory)/'frame.trace';trigger=Path(directory)/'arm'
    subprocess.run([sys.argv[1],str(output),str(trigger)],check=True,timeout=10)
    if not diagnostics:
        assert trigger.exists(),'Production consumed a diagnostic trigger'
        assert not output.exists(),'Production emitted a frame trace'
        print('PASS: production ignores timeline capture and trigger selectors')
        sys.exit(0)
    assert not trigger.exists(),'Trigger was not consumed'
    assert output.read_text().startswith('# ps3_ftrace start_us=')
    header,names,spans=load(output)
    assert len(spans)>20,'No useful spans loaded'
    print('PASS: control-file arming and original timeline format')
