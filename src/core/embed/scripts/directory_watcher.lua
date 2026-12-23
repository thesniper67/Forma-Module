
local DirectoryWatcher = {}

local function makeFallbackSignal()
    local listeners = {}
    local sig = {}
    function sig:Connect(fn)
        local conn = { _fn = fn, _connected = true }
        function conn:Disconnect()
            self._connected = false
        end
        table.insert(listeners, conn)
        return conn
    end
    function sig:Fire(...)
        for _, conn in ipairs(listeners) do
            if conn._connected then
                task.spawn(conn._fn, ...)
            end
        end
    end
    return sig
end

function DirectoryWatcher.new(path)
    assert(type(path) == "string", "DirectoryWatcher.new expects a string path")
    local snapshot = __fs_dir_snapshot(path)

    local destroyed = false
    local onChanged = (Signal and Signal.new) and Signal.new() or makeFallbackSignal()
    local watcher = {
        OnChanged = onChanged,
    }

    function watcher:Destroy()
        destroyed = true
    end

    task.spawn(function()
        while not destroyed do
            task.wait(0.05)
            if destroyed then
                break
            end
            local ok, nextSnap = pcall(__fs_dir_snapshot, path)
            if not ok or type(nextSnap) ~= "table" then
                break
            end

            for filePath, stamp in pairs(nextSnap) do
                if destroyed then
                    break
                end
                if snapshot[filePath] ~= stamp then
                    onChanged:Fire(filePath)
                end
            end
            for filePath in pairs(snapshot) do
                if destroyed then
                    break
                end
                if nextSnap[filePath] == nil then
                    onChanged:Fire(filePath)
                end
            end

            snapshot = nextSnap
        end
    end)

    return watcher
end

return DirectoryWatcher
