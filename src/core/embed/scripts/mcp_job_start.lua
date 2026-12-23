
local id, preamble, body, argsJson = ...
local genv = (getgenv and getgenv()) or _G
genv.__mcp_jobs = genv.__mcp_jobs or {}
local job = { done = false }
genv.__mcp_jobs[id] = job
local HttpService = game:GetService("HttpService")
local fn, err = loadstring(preamble .. "\n" .. body, "=mcp_tool")
if not fn then
    job.done = true
    job.ok = false
    job.err = "compile: " .. tostring(err)
    return "started"
end
task.spawn(function()
    local ok, res = xpcall(function()
        return fn(HttpService:JSONDecode(argsJson), id, job)
    end, function(e) return debug.traceback(tostring(e), 2) end)
    if ok then
        local eok, enc = pcall(HttpService.JSONEncode, HttpService, res)
        job.ok = eok
        if eok then job.result = enc else job.err = "encode: " .. tostring(enc) end
    else
        job.ok = false
        job.err = tostring(res)
    end
    job.done = true
end)
return "started"
