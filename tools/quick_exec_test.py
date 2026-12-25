import sys, time, json, subprocess, os
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from auto_sunc import launch_place, kill_roblox, port_ready, send_script_bytes, process_alive, find_player_log, LogTail, console_lines, safe_print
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
send_script_bytes(READINESS + b"print('HELLO_QUICK_123')\ntask.wait(1)\nprint('HELLO_QUICK_456')\n")
print('sent', flush=True)
start = time.time()
tail = LogTail()
plog = None
for _ in range(40):
    time.sleep(1)
    if plog is None:
        plog = find_player_log(start - 30)
    if plog:
        out = tail.read(plog)
        for line in console_lines(out):
            if 'HELLO_QUICK' in line:
                print('GOT', line, flush=True)
print('done', flush=True)
