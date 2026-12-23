
do
    local WebSocket = {}

    function WebSocket.connect(url)
        local id, openErr = __ws_open(url)
        if type(id) ~= "number" then
            error(tostring(openErr or "WebSocket.connect failed"), 2)
        end

        local function makeEvent()
            local ok, inst = pcall(function()
                return Instance.new("BindableEvent")
            end)
            if ok and inst and inst.Event then
                return {
                    Event = inst.Event,
                    Fire = function(self, ...)
                        inst:Fire(...)
                    end
                }
            end
            local sig = Signal.new()
            return {
                Event = sig,
                Fire = function(self, ...)
                    sig:Fire(...)
                end
            }
        end

        local messages = makeEvent()
        local closed = makeEvent()
        local localClosed = false

        local socket = {}
        socket.IsClosed = false
        socket.OnMessage = messages.Event
        socket.OnClose = closed.Event

        function socket.Send(self, message, binary)
            if self ~= socket then
                binary = message
                message = self
            end
            if socket.IsClosed or localClosed then
                return
            end
            local payload
            if type(message) == "string" then
                payload = message
            else
                payload = tostring(message)
            end
            if type(binary) == "boolean" then
                __ws_send(id, payload, binary)
            else
                __ws_send(id, payload)
            end
        end

        function socket.Close(self)
            if localClosed then
                return
            end
            localClosed = true
            socket.IsClosed = true
            __ws_close(id)
        end

        socket.send = socket.Send
        socket.close = socket.Close

        task.spawn(function()
            while true do
                local inbox, done = __ws_poll(id)

                if inbox then
                    for index = 1, #inbox do
                        local entry = inbox[index]
                        if type(entry) == "table" then
                            messages:Fire(entry[1], entry[2] == true)
                        else
                            messages:Fire(entry, false)
                        end
                    end
                end

                if done then
                    socket.IsClosed = localClosed
                    closed:Fire()
                    break
                end

                task.wait(0.03)
            end
        end)

        return socket
    end

    WebSocket.Connect = WebSocket.connect
    WebSocket.New = WebSocket.connect
    WebSocket.new = WebSocket.connect

    local genv = getgenv and getgenv() or _G
    genv.WebSocket = WebSocket
    genv.websocket = WebSocket

    if type(genv.syn) ~= "table" then
        genv.syn = {}
    end

    genv.syn.websocket = WebSocket
    if type(request) == "function" then
        genv.syn.request = request
        genv.syn.http_request = request
    end
    if type(set_thread_identity) == "function" then
        genv.syn.set_thread_identity = set_thread_identity
    end
    if type(get_thread_identity) == "function" then
        genv.syn.get_thread_identity = get_thread_identity
    end
    if type(queue_on_teleport) == "function" then
        genv.syn.queue_on_teleport = queue_on_teleport
    end

    -- CoreGui is the only container game scripts cannot reach, so moving the
    -- GUI there is what actually protects it. Resolve gethui at call time:
    -- asking for it while the environment is still initialising would create
    -- the hidden container before the client finishes booting.
    genv.syn.protect_gui = function(gui)
        if typeof(gui) == "Instance" then
            pcall(function() gui.Parent = gethui() end)
        end
        return gui
    end
    genv.syn.unprotect_gui = function(gui)
        if typeof(gui) == "Instance" then
            pcall(function() gui.Parent = game:GetService("Players").LocalPlayer.PlayerGui end)
        end
        return gui
    end

    _G.WebSocket = WebSocket
    _G.websocket = WebSocket
    shared.WebSocket = WebSocket
    shared.websocket = WebSocket
end
