"""Render each requested page into the app's hidden desktop framebuffer."""
import argparse
import json
import secrets
import socket
import shutil
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from mock_pi import MockPi
from test_sender import Sender

def free_port():
    # Keep receiver destinations below the default ephemeral range so a peer's
    # bind(0) cannot claim the chosen port before the GUI starts receiving.
    for _ in range(100):
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
            port = 12000 + secrets.randbelow(18000)
            try:
                sock.bind(('127.0.0.1',port))
                return port
            except OSError:
                continue
    raise RuntimeError('No free UDP port for GUI smoke test')

def main():
    labels = {
        'connections': 'Setup', 'models': 'Model', 'preview': 'Preview', 'targeting': 'Targets',
        'activation': 'When it runs', 'movement': 'Movement', 'rcs': 'RCS', 'auto-click': 'Triggerbot',
        'silent-aim': 'Silent Aim',
        'profiles': 'Profiles', 'data-capture': 'Capture and replay', 'app': 'App settings',
        'diagnostics': 'Diagnostics',
    }
    pages = list(labels)
    if sys.platform == "win32":
        labels["spike"] = "Spike Tracker"
        pages.insert(pages.index("targeting"), "spike")
    aliases=dict(setup='connections',detect='targeting',mouse='activation',human='movement',
                 saved='profiles',settings='app',hub='diagnostics',targets='targeting',triggerbot='auto-click',
                 **{'mouse-control': 'activation', 'save-images': 'data-capture', 'app-settings': 'app'})
    parser=argparse.ArgumentParser()
    parser.add_argument('executable')
    parser.add_argument('--page',choices=pages+list(aliases),default='connections')
    parser.add_argument('--all-pages',action='store_true')
    parser.add_argument('--compact',action='store_true',help='Render at the minimum supported window size')
    parser.add_argument('--search-checks',action='store_true',help='Check settings search routes to the right category')
    parser.add_argument('--preference-checks',action='store_true',help='Render enabled global and near-target preference controls')
    parser.add_argument('--color-checks',action='store_true',help='Render HSV-only and hybrid color controls')
    args=parser.parse_args()
    cases=[(page,None,None,None) for page in (pages if args.all_pages else [args.page])]
    if args.search_checks:
        cases += [('connections',query,target,None) for query,target in
                  [('recoil','rcs'),('prediction','targeting'),('smoothing','movement'),('abcurves','movement'),
                   ('triggerbot spray','auto-click'),('flick aim','activation'),
                   ('silent aim','silent-aim'),('move, click, and return','silent-aim'),
                   ('dataset','data-capture'),('mouse sensitivity','movement'),
                   ('maximum frame age','activation'),('class preference','targeting'),
                   ('keep current target','targeting'),
                   ('proximity','targeting'),('hsv','targeting'),('separate window','preview'),
                   ('setup file',['connections','profiles']),('python','connections'),
                   ('discover','connections'),
                   ('mouse control',['activation','movement','rcs','auto-click','silent-aim']),
                   ('does-not-exist',None)]]
        cases.append(('mouse-control',None,None,None))
    if args.preference_checks:
        cases += [('targeting',None,None,mode) for mode in ('global','near')]
    if args.color_checks:
        cases += [('targeting',None,None,mode) for mode in ('only','hybrid')]
        cases += [('auto-click',None,None,'only')]
    for page,query,expected,preference in cases:
        suffix = '-compact' if args.compact else ''
        if query:
            suffix += '-find-'+query
        if preference:
            suffix += '-preference-'+preference
        for filename in ('gui-smoke.bmp','gui-smoke-state.json'):
            Path(filename).unlink(missing_ok=True)
        pi=MockPi(port=0).start()
        port=free_port()
        sender=Sender(port=port).start()
        try:
            result=subprocess.run([str(Path(args.executable).resolve()),'--smoke-test','--page='+page,
                '--test-frame-port='+str(port),'--test-pi-port='+str(pi.sock.getsockname()[1])]
                + (['--compact'] if args.compact else []) + (['--find='+query.replace(' ','+')] if query else [])
                + ([('--test-color=' if preference in ('only','hybrid') else '--test-preference=')
                    +preference] if preference else []),timeout=20,
                creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
            # Retain this case's diagnostics before assertions can abort the run.
            for source,extension in [('gui-smoke.bmp','.bmp'),('gui-smoke-state.json','.json')]:
                if Path(source).exists():
                    shutil.copyfile(source,'gui-smoke-'+page+suffix+extension)
            assert result.returncode==0, f'{page}: GUI returned {result.returncode}'
            assert pi.commands and all(not c['dx'] and not c['dy'] and not c['buttons'] for c in pi.commands), \
                'Disarmed GUI may emit only fail-safe shutdown release snapshots'
            assert Path('gui-smoke.bmp').stat().st_size>10000
            state=json.loads(Path('gui-smoke-state.json').read_text())
            assert not state['armed'], 'Browsing settings must keep assistance disarmed'
            assert state['header_arm'] == 'Disarmed', state
            assert state['header_summary'] == 'Video: Sender (LAN)  |  Mouse: Simulated mouse  |  Aim: Tracking', state
            assert state['header_top_right'] and abs(state['header_right_gap']) < 2, state
            assert state['navigation_overflow'] < 1, 'Every category must fit in the sidebar: '+str(state)
            assert state['label'] == labels[state['page']], state
            if preference in ('only','hybrid'):
                assert state['color_mode'] == (1 if preference == 'only' else 2), state
            elif preference:
                assert state['preferred_class'] == 0, state
                assert state['preference_type'] == (preference == 'near'), state
            if query:
                expected_pages = ([expected] if isinstance(expected, str) else expected) or []
                assert state['visible'] == expected_pages, (query, state)
                if expected_pages:
                    assert state['page'] == expected_pages[0], (query, state)
            else:
                assert state['page'] == aliases.get(page,page) and state['visible'] == pages, state
            print(page+suffix+': category, search, rendering, sync and disarmed startup passed.',flush=True)
        finally:
            sender.stop(); pi.stop()
if __name__=='__main__': main()
