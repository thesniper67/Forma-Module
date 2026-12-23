pcall(task.defer, function()
    local original = _G.getloadedmodules
    _G.getloadedmodules = function(...)
        local result = original(...)
        local seen = {}
        for _, module in ipairs(result) do seen[module] = true end
        local player = game:GetService("Players").LocalPlayer
        local playerScripts = player and player:FindFirstChild("PlayerScripts")
        local candidates = {
            game:GetService("StarterPlayer"):FindFirstChild("PlayerModule", true),
            playerScripts and player:FindFirstChild("PlayerScripts") and playerScripts:FindFirstChild("PlayerModule", true),
        }
        for _, module in ipairs(candidates) do
            if typeof(module) == "Instance" and module:IsA("ModuleScript") and not seen[module] then
                seen[module] = true
                result[#result + 1] = module
            end
        end
        return result
    end
end)