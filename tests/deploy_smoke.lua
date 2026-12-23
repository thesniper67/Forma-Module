-- Post-deploy smoke suite for the encrypted embedded Lua build.
-- Run in the executor UI or via:
--   python tools/send_script.py -f tests/deploy_smoke.lua
-- Writes forma_deploy_smoke_result.json into the Forma workspace.

local HttpService = game:GetService("HttpService")
local env = getgenv()

-- Environment libraries are scheduled asynchronously during init.
task.wait(0.1)

local results = {}
local function check(name, fn)
    local ok, err = pcall(fn)
    results[#results + 1] = {
        name = name,
        pass = ok,
        error = ok and "" or tostring(err),
    }
end

local function assertEqual(actual, expected, label)
    if actual ~= expected then
        error(string.format("%s: expected %s, got %s", label or "value", tostring(expected), tostring(actual)), 2)
    end
end

local function assertTrue(value, label)
    if not value then
        error((label or "value") .. ": expected truthy", 2)
    end
end

local function assertNear(actual, expected, label)
    if type(actual) ~= "number" or math.abs(actual - expected) > 1e-6 then
        error(string.format("%s: expected %s, got %s", label or "value", tostring(expected), tostring(actual)), 2)
    end
end

check("build identity is intact and trusted", function()
    assertEqual(type(getbuildinfo), "function", "getbuildinfo type")
    local info = getbuildinfo()
    assertEqual(type(info.version), "string", "version")
    assertEqual(type(info.version_full), "string", "version_full")
    assertEqual(type(info.build), "string", "build")
    assertEqual(type(info.commit), "string", "commit")
    assertEqual(type(info.brand), "string", "brand")
    assertTrue(#info.build >= 8, "build id length")
    assertTrue(#info.commit >= 4, "commit length")
    assertTrue(string.find(info.brand, "forma", 1, true) ~= nil, "brand includes forma")
    assertEqual(type(info.protocol_salt), "number", "protocol_salt")
    assertTrue(info.protocol_salt >= 0 and info.protocol_salt <= 4294967295, "protocol_salt unsigned uint32")
    assertEqual(info.lua_anchor, true, "lua watermark anchor")
    assertEqual(info.intact, true, "watermark intact")
    assertTrue(info.trust == "unsigned" or info.trust == "official", "trust=" .. tostring(info.trust))
    assertTrue(string.find(info.version_full, info.build, 1, true) ~= nil, "version_full includes build")

    local version = getexecutorversion()
    assertEqual(type(version), "string", "executor version")
    assertTrue(string.find(version, info.build, 1, true) ~= nil, "executor version includes build")

    local expected = rawget(env, "__forma_expected_build")
    if type(expected) == "string" and #expected > 0 then
        assertEqual(info.build, expected, "expected build id")
    end
end)

check("Signal library decrypts and dispatches", function()
    assertEqual(type(env.Signal), "table", "Signal table")
    assertEqual(env.VoltSignal, env.Signal, "VoltSignal alias")
    assertEqual(env.RealSignal, env.Signal, "RealSignal alias")
    local sig = env.Signal.new()
    local got = {}
    local conn = sig:Connect(function(a, b)
        got[1] = a
        got[2] = b
    end)
    assertEqual(conn.Connected, true, "Connected")
    sig:Fire(4080, "ok")
    task.wait(0.1)
    assertEqual(got[1], 4080, "fire arg 1")
    assertEqual(got[2], "ok", "fire arg 2")
    conn:Disconnect()
    assertEqual(conn.Connected, false, "Disconnected")
    sig:Fire(1, "ignored")
    task.wait(0.05)
    assertEqual(got[1], 4080, "disconnected callback not called")

    local onceCount = 0
    local once = sig:Once(function()
        onceCount = onceCount + 1
    end)
    assertEqual(type(once.Disconnect), "function", "Once handle")
    sig:Fire()
    sig:Fire()
    task.wait(0.1)
    assertEqual(onceCount, 1, "Once fires once")
end)

check("json library decodes and encodes", function()
    assertEqual(type(env.json), "table", "json table")
    assertEqual(type(env.json.encode), "function", "json.encode")
    assertEqual(type(env.json.decode), "function", "json.decode")
    assertEqual(type(env.json.getPath), "function", "json.getPath")
    local decoded = env.json.decode('{"alpha":1,"nested":{"value":"ok"},"arr":[1,2,3]}')
    assertEqual(decoded.alpha, 1, "alpha")
    assertEqual(decoded.nested.value, "ok", "nested.value")
    assertEqual(decoded.arr[2], 2, "arr[2]")
    assertEqual(env.json.getPath(decoded, "nested.value"), "ok", "getPath")
    local encoded = env.json.encode({ flag = true, count = 3 })
    local roundtrip = env.json.decode(encoded)
    assertEqual(roundtrip.flag, true, "roundtrip.flag")
    assertEqual(roundtrip.count, 3, "roundtrip.count")
end)

check("time filter library loads", function()
    assertEqual(type(env.Duration), "table", "Duration")
    assertEqual(type(env.Stopwatch), "table", "Stopwatch")
    assertEqual(type(env.Timer), "table", "Timer")
    assertEqual(type(env.getfilter), "function", "getfilter")
    assertEqual(type(env.ArgCountFilter), "table", "ArgCountFilter")
    assertNear(env.Duration.FromSeconds(1.5).Seconds, 1.5, "Duration seconds")
    assertNear(env.Duration.FromMilliseconds(250).Milliseconds, 250, "Duration milliseconds")
    assertTrue(env.Duration.FromSeconds(2) > env.Duration.FromSeconds(1), "Duration comparison")
    local stopwatch = env.Stopwatch.new()
    stopwatch:Start()
    task.wait(0.02)
    stopwatch:Stop()
    assertTrue(stopwatch.ElapsedTime.Seconds >= 0, "Stopwatch elapsed")
    local timer = env.Timer.new()
    assertEqual(type(timer.OnElapsed), "table", "Timer.OnElapsed")
    local filter = env.ArgCountFilter.new(1)
    assertTrue(string.find(tostring(filter), "ArgCountFilter", 1, true) ~= nil, "filter kind")
end)

check("WebSocket library is exposed without dialing", function()
    local ws = env.WebSocket or env.websocket
    assertEqual(type(ws), "table", "WebSocket table")
    assertEqual(type(ws.connect), "function", "WebSocket.connect")
    assertEqual(ws.Connect, ws.connect, "WebSocket.Connect alias")
end)

check("input helpers are installed", function()
    assertEqual(env.__rxs_input_vim, true, "input script marker")
    for _, name in ipairs({
        "mousemoveabs",
        "mousemoverel",
        "mousescroll",
        "mouse1press",
        "mouse1release",
        "mouse1click",
        "mouse2click",
        "mouse3click",
        "keypress",
        "keyrelease",
        "keyclick",
    }) do
        assertEqual(type(env[name]), "function", name)
    end
end)

check("loaded modules wrapper is installed", function()
    assertEqual(type(getloadedmodules), "function", "getloadedmodules")
    local ok, modules = pcall(getloadedmodules)
    assertTrue(ok, "getloadedmodules call: " .. tostring(modules))
    assertEqual(type(modules), "table", "loaded modules table")
end)

check("actor environment hooks are installed", function()
    assertEqual(type(run_on_actor), "function", "run_on_actor")
    assertEqual(type(isparallel), "function", "isparallel")
    assertEqual(typeof(env.on_actor_added), "Instance", "on_actor_added instance")
    assertEqual(env.on_actor_added.ClassName, "BindableEvent", "on_actor_added class")
    assertEqual(type(env.on_actor_state_created), "table", "on_actor_state_created")
    assertEqual(type(env.on_actor_state_created.Connect), "function", "on_actor_state_created.Connect")
    assertEqual(type(env.on_actor_state_created.Fire), "function", "on_actor_state_created.Fire")
end)

check("MessageBox global decrypts", function()
    assertEqual(type(MessageBox), "table", "MessageBox table")
    assertEqual(MessageBox.Icons.Information, 0x40, "Information icon")
    assertEqual(MessageBox.Icons.Error, 0x10, "Error icon")
    assertEqual(type(MessageBox.new), "function", "MessageBox.new")
    local box = MessageBox.new({ Yield = false })
    assertEqual(type(box.Show), "function", "box.Show")
    assertEqual(type(box.Close), "function", "box.Close")
    assertEqual(type(box.OnChoice), "function", "box.OnChoice")
    local choice
    box:OnChoice(function(value)
        choice = value
    end)
    box:Close()
    task.wait(0.05)
    assertEqual(choice, "ForceClosed", "close callback")
    assertEqual(box:Show(), nil, "closed show returns nil")
end)

check("DirectoryWatcher global decrypts and watches", function()
    assertEqual(type(DirectoryWatcher), "table", "DirectoryWatcher table")
    assertEqual(type(DirectoryWatcher.new), "function", "DirectoryWatcher.new")
    local dir = "__forma_watch_smoke_4080"
    pcall(delfolder, dir)
    makefolder(dir)
    writefile(dir .. "/probe.txt", "a")
    local watcher = DirectoryWatcher.new(dir)
    local changed = {}
    local conn = watcher.OnChanged:Connect(function(path)
        changed[#changed + 1] = path
    end)
    task.wait(0.1)
    writefile(dir .. "/probe.txt", "ab")
    local deadline = os.clock() + 1.5
    while #changed == 0 and os.clock() < deadline do
        task.wait(0.05)
    end
    watcher:Destroy()
    conn:Disconnect()
    pcall(delfile, dir .. "/probe.txt")
    pcall(delfolder, dir)
    assertTrue(#changed > 0, "onChanged fired for changed file")
end)

local passed, failed = 0, 0
for _, result in ipairs(results) do
    if result.pass then
        passed = passed + 1
    else
        failed = failed + 1
    end
end

local build = "unknown"
if type(getbuildinfo) == "function" then
    local ok, info = pcall(getbuildinfo)
    if ok and type(info) == "table" and type(info.build) == "string" then
        build = info.build
    end
end

local report = {
    ok = failed == 0,
    build = build,
    passed = passed,
    failed = failed,
    total = #results,
    results = results,
    manual = {
        "Open Explorer panel and verify tree snapshot renders",
        "Select an instance and verify Properties panel renders",
        "Verify tool pick / move / rotate / scale gizmo helpers",
        "Open MCP client and call get_health + get_api_manifest",
    },
}

for _, result in ipairs(results) do
    if not result.pass then
        print(string.format("[forma-deploy-smoke] FAIL %s: %s", result.name, result.error))
    end
end

writefile("forma_deploy_smoke_result.json", HttpService:JSONEncode(report))
print(string.format("[forma-deploy-smoke] %d/%d passed (%d failed) build=%s", passed, #results, failed, build))
return report
