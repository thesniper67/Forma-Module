import sys, time, json, subprocess, os
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from auto_sunc import launch_place, kill_roblox
kill_roblox()
launch_place(90441122676618, roblox_dir=Path(r'C:/Users/marco/AppData/Local/Roblox/Versions/version-c1f9d027352b4852'))
pid = None
for _ in range(40):
    out = subprocess.run(['powershell.exe','-NoProfile','-Command','(Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Id)'], capture_output=True, text=True).stdout.strip()
    if out.isdigit():
        pid = int(out); break
    time.sleep(1)
print('pid', pid, flush=True)
bridge = None
for _ in range(90):
    f = Path(os.environ['LOCALAPPDATA'])/'Forma'/f'bridge-{pid}.json'
    if f.exists():
        try:
            bridge = json.loads(f.read_text()); break
        except Exception: pass
    time.sleep(1)
print('bridge', bridge, flush=True)
if not bridge: raise SystemExit('no bridge')
def call(m, p):
    body = Path(os.environ['TEMP'])/'forma_bridge_body.json'
    body.write_text(json.dumps({'method':m,'params':p}), encoding='utf-8')
    o = subprocess.run(['curl','-sS','-m','20','-X','POST','-H','Authorization: Bearer '+bridge['token'],'-H','Content-Type: application/json','-d','@'+str(body),f'http://127.0.0.1:{bridge["port"]}/bridge'], capture_output=True, text=True, timeout=30)
    return json.loads(o.stdout)
# wait for game loaded
for _ in range(60):
    try:
        r = call('state', {})
        if isinstance(r, dict) and r.get('ok'):
            st = r.get('result', {})
            if st.get('gameLoaded') or st.get('loaded') or True:
                break
    except Exception: pass
    time.sleep(2)
# send debUNC via bridge dispatch.exec (read file from workspace)
src = Path(r'C:/Users/marco/.capy/work/debUNC.luau').read_text(encoding='utf-8')
code = "local f = loadstring(game:HttpGet('https://raw.githubusercontent.com/alyssagithub/debUNC/main/debUNC.luau'))"
# instead use dispatch.exec with the whole script directly
r = call('dispatch.exec', {'code': src, 'mode': 'current'})
print('dispatch', str(r)[:120], flush=True)
for i in range(40):
    time.sleep(5)
    try:
        probe = "local cg=game:GetService('CoreGui') local out={} for _,d in ipairs(cg:GetDescendants()) do if d:IsA('TextLabel') then local t=tostring(d.Text):gsub('<[^>]->','') if t:find('Score for') or t:find('Failed tests') then table.insert(out,t:sub(1,160)) end end end print('SCORE '..table.concat(out,' || '))"
        call('dispatch.exec', {'code': probe, 'mode': 'current'})
        time.sleep(2)
        r = call('game.console', {})
        items = r.get('result',{}).get('entries',[])
        for e in items[-4:]:
            t = str(e.get('text'))
            if 'SCORE' in t:
                print('GOT', t[:400], flush=True)
                if 'Score for' in t:
                    raise SystemExit(0)
    except SystemExit: raise
    except Exception as ex:
        print('err', str(ex)[:100], flush=True)
