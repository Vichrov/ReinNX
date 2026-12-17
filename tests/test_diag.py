"""Exercise the production reporter on a real file and worker with model Switch APIs."""
from pathlib import Path
import subprocess
import sys
import tempfile
with tempfile.TemporaryDirectory() as work:
    work = Path(work)
    folder = work/'rein-nx/logs'; folder.mkdir(parents=True)
    report = folder/'run-test.log.crash'
    for mode in ('clean','exception','abort','stall','candidates','unavailable'):
        subprocess.run([Path(sys.argv[1]).resolve(),mode],cwd=work,timeout=4,check=True)
        if mode == 'clean':
            assert not report.exists()
        else:
            text = report.read_text()
            assert 'call=pthread_mutex_lock object=0x111 guest_lr=0x' in text
            if mode!='candidates': assert 'guest_lr=0x222' in text
            assert text.startswith('REIN-NX DIAGNOSTICS 1\nOPEN') and 'ctor=123' in text
            if mode == 'abort':
                assert 'GUEST ABORT guest_lr=0x98700 thread=0x' in text
            elif mode == 'exception':
                assert 'EXCEPTION' in text and 'pc=0x456789' in text and 'x28=0x9911' in text
            else:
                assert 'STALL idle_ms=' in text and 'EXIT requested with +' in text
                if mode=='candidates':
                    assert all(line.count('candidate_lr=')==2 for line in text.splitlines() if 'dump_rc=' in line)
                    assert 'candidate_lr=' in text
                else: assert ('frame_lr=0x1004 frame_lr=0x2008' if mode=='stall' else 'thread sampling unavailable') in text
            report.unlink()
        print(f'PASS diagnostic reporter: {mode}')
