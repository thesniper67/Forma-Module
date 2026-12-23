
local Signal = {}
Signal.__index = Signal

function Signal.new()
    local self = setmetatable({}, Signal)
    self._connections = {}
    return self
end

function Signal:Connect(callback)
    local connections = self._connections
    local conn = { Connected = true, _connected = true, _callback = callback, _signal = self }
    local function disconnect()
        if not conn.Connected then return end
        conn.Connected = false
        conn._connected = false
        for i = #connections, 1, -1 do
            if connections[i] == conn then
                table.remove(connections, i)
                break
            end
        end
    end
    conn.Disconnect = disconnect
    conn.Destroy = disconnect
    table.insert(connections, conn)
    return conn
end

function Signal:Once(callback)
    local conn
    conn = self:Connect(function(...)
        if conn then conn:Disconnect() end
        callback(...)
    end)
    return conn
end

function Signal:Fire(...)
    local snapshot = table.clone(self._connections)
    for i = 1, #snapshot do
        local conn = snapshot[i]
        if conn.Connected then
            task.spawn(conn._callback, ...)
        end
    end
end

function Signal:Wait()
    local thread = coroutine.running()
    local conn
    conn = self:Connect(function(...)
        if conn then conn:Disconnect() end
        if coroutine.status(thread) == "suspended" then
            task.spawn(thread, ...)
        end
    end)
    return coroutine.yield()
end

function Signal:DisconnectAll()
    local connections = self._connections
    for i = #connections, 1, -1 do
        connections[i].Connected = false
        connections[i]._connected = false
        connections[i] = nil
    end
end

Signal.Destroy = Signal.DisconnectAll
Signal = Signal
getgenv().Signal = Signal
getgenv().VoltSignal = Signal
getgenv().PsmSignal = Signal
getgenv().RealSignal = Signal
