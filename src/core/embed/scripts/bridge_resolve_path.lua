local function resolvePath(parts, indices)
    local cur = game
    for i, name in ipairs(parts) do
        if not (cur == game and name == "game") then
            local nxt = nil
            local want = indices and indices[i]
            if want then
                local okk, kids = pcall(function() return cur:GetChildren() end)
                if okk and type(kids) == "table" then
                    local cand = kids[want + 1]
                    if cand and cand.Name == name then nxt = cand end
                end
            end
            if not nxt then nxt = cur:FindFirstChild(name) end
            if not nxt and cur == game then
                local ok, svc = pcall(game.GetService, game, name)
                if ok then nxt = svc end
            end
            if not nxt then return nil end
            cur = nxt
        end
    end
    return cur
end
