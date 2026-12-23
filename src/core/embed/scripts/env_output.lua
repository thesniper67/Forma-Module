
pcall(function()
    local push = __forma_output
    if type(push) ~= "function" then return end
    __forma_output = nil
    local logService = game:GetService("LogService")
    if not logService then return end
    logService.MessageOut:Connect(function(message, messageType)
        local kind = "info"
        if messageType == Enum.MessageType.MessageWarning then
            kind = "warn"
        elseif messageType == Enum.MessageType.MessageError then
            kind = "error"
        elseif messageType == Enum.MessageType.MessageOutput then
            kind = "output"
        end
        pcall(push, tostring(message), kind)
    end)
end)
