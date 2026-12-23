
do
    local genv = getgenv()
    local added = Instance.new("BindableEvent")
    added.Name = "on_actor_added"
    genv.on_actor_added = added
    local createdPublic, created = Signal.newReadOnly()
    genv.on_actor_state_created = createdPublic
    local seen = {}
    local function markAdded(actor)
        if seen[actor] then return false end
        seen[actor] = true
        return true
    end
    pcall(function()
        game.DescendantAdded:Connect(function(inst)
            if typeof(inst) == "Instance" and inst:IsA("Actor") and markAdded(inst) then
                added:Fire(inst)
            end
        end)
    end)
    local origRun = genv.run_on_actor
    if type(origRun) == "function" then
        local function wrap(...)
            local args = table.pack(...)
            local results = table.pack(origRun(table.unpack(args, 1, args.n)))
            local actor = args[1]
            if typeof(actor) == "Instance" and actor:IsA("Actor") then
                if markAdded(actor) then added:Fire(actor) end
                created:Fire(actor)
            end
            return table.unpack(results, 1, results.n)
        end
        genv.run_on_actor = wrap
        genv.runonactor = wrap
    end
end
