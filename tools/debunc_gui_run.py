import sys, time, json, subprocess, os, glob
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from auto_sunc import launch_place, kill_roblox, port_ready, send_script_bytes
kill_roblox()
launch_place(90441122676618, roblox_dir=Path(r'C:/Users/marco/AppData/Local/Roblox/Versions/version-c1f9d027352b4852'))
pid = None
for _ in range(60):
    out = subprocess.run(['powershell.exe','-NoProfile','-Command','(Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Id)'], capture_output=True, text=True).stdout.strip()
    if out.isdigit():
        pid = int(out); break
    time.sleep(1)
print('pid', pid, flush=True)
for _ in range(120):
    if port_ready(): break
    time.sleep(0.5)
print('port ready', flush=True)
READINESS = b'local players = game:GetService("Players")\nif not game:IsLoaded() then game.Loaded:Wait() end\nlocal player = players.LocalPlayer\nwhile not player do task.wait(); player = players.LocalPlayer end\ntask.wait(3)\n'
script = Path(r'C:/Users/marco/.capy/work/debUNC.luau').read_bytes()
send_script_bytes(READINESS + script)
print('sent', len(script), flush=True)
# wait for bridge registration
folder = Path(os.environ['LOCALAPPDATA'])/'Forma'
bridge = None
for _ in range(60):
    f = folder / f'bridge-{pid}.json'
    if f.exists():
        try:
            bridge = json.loads(f.read_text()); break
        except Exception: pass
    time.sleep(1)
print('bridge', bridge, flush=True)
def call(m, p):
    o = subprocess.run(['curl','-sS','-m','20','-X','POST','-H','Authorization: Bearer '+bridge['token'],'-H','Content-Type: application/json','-d',json.dumps({'method':m,'params':p}),f'http://127.0.0.1:{bridge["port"]}/bridge'], capture_output=True, text=True, timeout=30)
    return json.loads(o.stdout)
probe = """
local cg = game:GetService('CoreGui')
local out = {}
for _, d in ipairs(cg:GetDescendants()) do
  if d:IsA('TextLabel') then
    local t = tostring(d.Text):gsub('<[^>]->','')
    if t:find('Score for') or t:find('Failed tests') or t:find('Total tests') then table.insert(out, t:sub(1,200)) end
  end
end
print('SCORE '..table.concat(out, ' || '))
"""
for i in range(40):
    time.sleep(5)
    try:
        call('dispatch.exec', {'code': probe, 'mode': 'current'})
        time.sleep(2)
        r = call('game.console', {})
        items = r.get('result',{}).get('entries',[])
        for e in items[-6:]:
            t = str(e.get('text'))
            if 'SCORE' in t:
                print('GOT', t[:600], flush=True)
    except Exception as ex:
        print('probe err', ex, flush=True)
print('done', flush=True)
