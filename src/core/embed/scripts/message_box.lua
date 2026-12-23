
local MessageBox = {}
MessageBox.Icons = {
    Error = 0x10,
    Question = 0x20,
    Warning = 0x30,
    Information = 0x40,
}

function MessageBox.new(options)
    options = typeof(options) == "table" and options or {}
    local shouldYield = options.Yield ~= false
    local duration = typeof(options.Duration) == "number" and options.Duration or nil
    local callbacks = {}
    if typeof(options.Callback) == "function" then
        table.insert(callbacks, options.Callback)
    end

    local closed = false
    local doneEvent = Instance.new("BindableEvent")
    local delayThread = nil

    local function resolve(choice)
        if closed then
            return
        end
        closed = true
        if delayThread then
            pcall(task.cancel, delayThread)
            delayThread = nil
        end
        for _, cb in ipairs(callbacks) do
            task.spawn(cb, choice)
        end
        doneEvent:Fire(choice)
    end

    local box = {}
    function box:OnChoice(fn)
        if typeof(fn) == "function" then
            table.insert(callbacks, fn)
        end
    end

    function box:Show()
        if closed then
            return nil
        end
        if duration and duration > 0 then
            delayThread = task.delay(duration, function()
                resolve("TimedOut")
            end)
        end
        if shouldYield then
            return doneEvent.Event:Wait()
        end
        return nil
    end

    function box:Close()
        resolve("ForceClosed")
    end

    return box
end

return MessageBox
