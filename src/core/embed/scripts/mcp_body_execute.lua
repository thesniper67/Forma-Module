
local args, id, job = ...
if type(args.code) ~= "string" or args.code == "" then return { ok = false, error = "code is required" } end
local buf = {}
job.partial = buf
local function push(kind, ...)
    local n = select("#", ...)
    local t = {}
    for i = 1, n do t[i] = tostring((select(i, ...))) end
    buf[#buf + 1] = { kind = kind, text = table.concat(t, "\t") }
    if #buf > 500 then table.remove(buf, 1) end
end
genv.__mcp_io = genv.__mcp_io or {}
-- Capture the output for the caller AND pass it through to the real print/warn
-- so it still shows up in the game's console and any console UI.
local realPrint, realWarn = print, warn
genv.__mcp_io[id] = {
    print = function(...) push("print", ...) return realPrint(...) end,
    warn = function(...) push("warn", ...) return realWarn(...) end,
}
genv.__mcp_io[id - 20] = nil
local prefix = "local print, warn = __mcp_io[" .. tostring(id) .. "].print, __mcp_io[" .. tostring(id) .. "].warn; "
local fn, err = loadstring(prefix .. args.code, "=mcp")
if not fn then return { ok = false, error = tostring(err), output = buf } end
local res = table.pack(xpcall(fn, function(e) return debug.traceback(tostring(e), 2) end))
local out = { ok = res[1], output = buf }
if res[1] then
    out.returns = {}
    for i = 2, res.n do out.returns[#out.returns + 1] = ser(res[i]) end
else
    out.error = tostring(res[2])
end
return out
