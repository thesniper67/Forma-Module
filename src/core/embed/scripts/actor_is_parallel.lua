
local parallel_threads = setmetatable({}, { __mode = "k" })

local ok1, _orig_desync = pcall(function()
    return task.desynchronize
end)
local ok2, _orig_sync = pcall(function()
    return task.synchronize
end)

if ok1 and _orig_desync then
    task.desynchronize = function(...)
        _orig_desync(...)
        parallel_threads[coroutine.running()] = true
    end
end

if ok2 and _orig_sync then
    task.synchronize = function(...)
        _orig_sync(...)
        parallel_threads[coroutine.running()] = nil
    end
end

isparallel = function()
    return parallel_threads[coroutine.running()] == true
end
