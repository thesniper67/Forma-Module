-- Deterministic local smoke suite. No network access, no external downloads.
-- Run in the executor UI or via: python tools/ci_smoke.py --live
-- Writes forma_smoke_result.json into the Forma workspace.

local HttpService = game:GetService("HttpService")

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

check("base64 roundtrip", function()
    local payload = "forma\0smoke\255"
    assertEqual(base64decode(base64encode(payload)), payload, "payload")
end)

check("sha256 known vector", function()
    assertEqual(crypt.hash("abc", "sha256"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "digest")
end)

check("lz4 roundtrip", function()
    local payload = string.rep("forma-smoke-", 64)
    local packed = lz4compress(payload)
    assertEqual(lz4decompress(packed, #payload), payload, "payload")
end)

check("zstd roundtrip", function()
    local payload = string.rep("forma-smoke-", 64)
    local packed = zstdcompress(payload)
    assertEqual(zstddecompress(packed), payload, "payload")
end)

check("json roundtrip", function()
    local encoded = HttpService:JSONEncode({ alpha = 1, nested = { value = "ok" } })
    local decoded = HttpService:JSONDecode(encoded)
    assertEqual(decoded.alpha, 1, "alpha")
    assertEqual(decoded.nested.value, "ok", "nested.value")
end)

check("filesystem roundtrip", function()
    local path = "__forma_smoke_tmp.txt"
    writefile(path, "buffer-data")
    assertEqual(isfile(path), true, "isfile")
    assertEqual(readfile(path), "buffer-data", "readfile")
    delfile(path)
    assertEqual(isfile(path), false, "delfile")
end)

check("closures hook and restore", function()
    local function target(x)
        return x + 1
    end
    local original = hookfunction(target, function(x)
        return x * 10
    end)
    assertEqual(type(original), "function", "original handle")
    assertEqual(target(2), 20, "hooked result")
    restorefunction(target)
    assertEqual(target(2), 3, "restored result")
end)

check("getgenv identity", function()
    local env = getgenv()
    assertEqual(type(env), "table", "getgenv type")
    env.__forma_smoke_marker = 4080
    assertEqual(getgenv().__forma_smoke_marker, 4080, "marker")
    env.__forma_smoke_marker = nil
end)

check("instance lookup", function()
    local players = game:GetService("Players")
    assertEqual(players.ClassName, "Players", "Players class")
    local instances = getinstances()
    assertEqual(type(instances), "table", "getinstances type")
    if #instances == 0 then
        error("getinstances returned an empty table")
    end
    local clone = cloneref(players)
    assertEqual(clone.ClassName, "Players", "cloneref class")
end)

check("getperf reports numeric perf counters", function()
    assertEqual(type(getperf), "function", "getperf type")
    local perf = getperf()
    assertEqual(type(perf), "table", "perf table")
    for _, field in ipairs({ "compile_ms", "load_ms", "execute_ms", "total_ms", "source_bytes", "bytecode_bytes", "yields", "memory_bytes" }) do
        assertEqual(type(perf[field]), "number", field)
        if perf[field] < 0 then
            error(field .. " must be non-negative")
        end
    end
    assertEqual(type(perf.cache_hit), "boolean", "cache_hit")
    assertEqual(type(perf.global), "table", "global")
end)

check("getperf_history returns bounded records", function()
    assertEqual(type(getperf_history), "function", "getperf_history type")
    local history = getperf_history(4)
    assertEqual(type(history), "table", "history table")
    for _, entry in ipairs(history) do
        assertEqual(type(entry.execute_ms), "number", "execute_ms")
        assertEqual(type(entry.cache_hit), "boolean", "cache_hit")
        assertEqual(type(entry.yields), "number", "yields")
    end
end)

check("api manifest metadata table is populated", function()
    assertEqual(type(__forma_api_meta), "function", "meta function")
    local meta = __forma_api_meta()
    assertEqual(type(meta.getperf), "table", "getperf metadata")
    assertEqual(type(meta.getperf.signature), "string", "signature")
    assertEqual(type(meta.getperf.description), "string", "description")
end)

check("build identity metadata is exposed", function()
    assertEqual(type(getbuildinfo), "function", "getbuildinfo type")
    local info = getbuildinfo()
    assertEqual(type(info), "table", "build info table")
    assertEqual(type(info.version), "string", "version")
    assertEqual(type(info.version_full), "string", "version_full")
    assertEqual(type(info.build), "string", "build")
    assertEqual(type(info.commit), "string", "commit")
    assertEqual(type(info.brand), "string", "brand")
    assertEqual(type(info.protocol_salt), "number", "protocol_salt")
    assert(info.protocol_salt >= 0 and info.protocol_salt <= 4294967295, "protocol_salt unsigned")
    assertEqual(info.lua_anchor, true, "lua watermark anchor")
    assert(info.trust == "unsigned" or info.trust == "official", "build trust " .. tostring(info.trust))
    assertEqual(info.intact, true, "watermark intact")
    local version = getexecutorversion()
    assertEqual(type(version), "string", "executor version")
    assert(string.find(version, info.build, 1, true) ~= nil, "version includes build id")
end)

local passed, failed = 0, 0
for _, result in ipairs(results) do
    if result.pass then
        passed = passed + 1
    else
        failed = failed + 1
    end
end

local executorName = "unknown"
if type(identifyexecutor) == "function" then
    local ok, name = pcall(identifyexecutor)
    if ok and name then
        executorName = tostring(name)
    end
end

local report = {
    ok = failed == 0,
    executor = executorName,
    passed = passed,
    failed = failed,
    total = #results,
    results = results,
}
local encoded = HttpService:JSONEncode(report)
writefile("forma_smoke_result.json", encoded)
print(string.format("[forma-smoke] %d/%d passed (%d failed)", passed, #results, failed))
