local Signal = {}
Signal.__index = Signal

function Signal.new()
    local self = setmetatable({}, Signal)
    self._connections = {}
    return self
end

-- Internal readonly signals share the connection list with a private firing
-- handle; the public side exposes Connect/Once/Wait but no Fire.
local ReadOnlySignalMethods = {}

function Signal.newReadOnly()
    local internal = Signal.new()
    local public = { _connections = internal._connections }
    return setmetatable(public, {
        __index = ReadOnlySignalMethods,
        __metatable = "The metatable is locked",
    }), internal
end

function Signal:Connect(callback)
    if type(callback) ~= "function" then
        error("Signal:Connect expects a function", 2)
    end

    local connections = self._connections
    local conn = {
        Connected = true,
        _connected = true,
        _callback = callback,
        _signal = self,
    }

    local function disconnect()
        if not conn.Connected then
            return
        end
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
    if type(callback) ~= "function" then
        error("Signal:Once expects a function", 2)
    end

    local conn
    conn = self:Connect(function(...)
        if conn then
            conn:Disconnect()
        end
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
        if conn then
            conn:Disconnect()
        end
        if coroutine.status(thread) == "suspended" then
            task.spawn(thread, ...)
        end
    end)
    return coroutine.yield()
end

function Signal:DisconnectAll()
    local connections = self._connections
    for i = #connections, 1, -1 do
        local conn = connections[i]
        conn.Connected = false
        conn._connected = false
        connections[i] = nil
    end
end

Signal.Destroy = Signal.DisconnectAll

ReadOnlySignalMethods.Connect = Signal.Connect
ReadOnlySignalMethods.Once = Signal.Once
ReadOnlySignalMethods.Wait = Signal.Wait

getgenv().Signal = Signal
getgenv().VoltSignal = Signal
getgenv().PsmSignal = Signal
getgenv().RealSignal = Signal