
local id, final = ...
local genv = (getgenv and getgenv()) or _G
local HttpService = game:GetService("HttpService")
local jobs = genv.__mcp_jobs
local job = jobs and jobs[id]
if not job then return HttpService:JSONEncode({ missing = true }) end
local out = { done = job.done, ok = job.ok, result = job.result, err = job.err }
if (not job.done) and final == 1 and job.partial then out.partial = job.partial end
if job.done or final == 1 then jobs[id] = nil end
local ok, enc = pcall(HttpService.JSONEncode, HttpService, out)
if ok then return enc end
return HttpService:JSONEncode({ done = job.done, ok = false, err = "poll encode: " .. tostring(enc) })
