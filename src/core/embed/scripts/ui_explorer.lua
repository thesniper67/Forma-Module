local state = ...
if type(state) ~= "table" then state = { ids = {}, next_id = 1 } end
if type(state.ids) ~= "table" then state.ids = {} end
if type(state.next_id) ~= "number" then state.next_id = 1 end

local ids = state.ids
local SLICE_SECONDS = 0.0015
local MAX_NODES = 25000

local function get_instance_id(inst)
    local id = ids[inst]
    if id == nil then
        id = state.next_id
        state.next_id = id + 1
        ids[inst] = id
    end
    return id
end

local slice_start = os.clock()
local function checkpoint()
    if os.clock() - slice_start >= SLICE_SECONDS then
        coroutine.yield()
        slice_start = os.clock()
    end
end

local service_order = {
    "Workspace", "Players", "Lighting", "MaterialService", "NetworkClient",
    "ReplicatedFirst", "ReplicatedStorage", "ServerScriptService", "ServerStorage",
    "StarterGui", "StarterPack", "StarterPlayer", "Teams", "SoundService", "Chat",
    "TextChatService", "LocalizationService"
}
local service_priority = {}
for i, name in ipairs(service_order) do
    service_priority[name] = i
end

local function worker()
    local nodes = {}
    local by_inst = {}
    local truncated = false

    local function make_node(inst)
        local id = get_instance_id(inst)
        local name = inst.Name
        if type(name) ~= "string" then name = tostring(name) end
        local cls = inst.ClassName
        if type(cls) ~= "string" then cls = tostring(cls) end
        local idx = #nodes + 1
        local lname = string.lower(name)
        local lcls = string.lower(cls)
        nodes[idx] = {
            name = name,
            cls = cls,
            lname = lname,
            lcls = lcls,
            parent = 0,
            inst = inst,
            id = id,
        }
        by_inst[inst] = idx
        return idx
    end

    local root_idx = make_node(game)
    local queue = { game }
    local qi = 1
    while qi <= #queue do
        local inst = queue[qi]
        qi += 1
        local pidx = by_inst[inst]
        local ok, kids = pcall(function() return inst:GetChildren() end)
        if ok and type(kids) == "table" then
            local n = #kids
            for i = 1, n do
                local child = kids[i]
                if child ~= nil and by_inst[child] == nil then
                    if #nodes >= MAX_NODES then
                        truncated = true
                        break
                    end
                    local cidx = make_node(child)
                    if cidx then
                        nodes[cidx].parent = pidx
                        queue[#queue + 1] = child
                    end
                end
                if (i % 63) == 0 then checkpoint() end
            end
        end
        if #nodes >= MAX_NODES then
            truncated = true
            break
        end
        if (qi % 31) == 0 then checkpoint() end
    end

    local children = {}
    for i = 1, #nodes do children[i] = {} end
    for i = 1, #nodes do
        local p = nodes[i].parent
        if i ~= root_idx and p > 0 and p ~= i and children[p] then
            local list = children[p]
            list[#list + 1] = i
        end
        if (i % 255) == 0 then checkpoint() end
    end

    local function less(a, b, is_root)
        if is_root then
            local na, nb = nodes[a].name, nodes[b].name
            local pa, pb = service_priority[na], service_priority[nb]
            if pa and pb then
                if pa ~= pb then return pa < pb end
            elseif pa then
                return true
            elseif pb then
                return false
            end
        end
        local an, bn = nodes[a].lname, nodes[b].lname
        if an == bn then
            local ac, bc = nodes[a].lcls, nodes[b].lcls
            if ac == bc then return a < b end
            return ac < bc
        end
        return an < bn
    end

    local function merge_sort(list, is_root)
        local n = #list
        if n <= 1 then return end
        if n <= 128 then
            table.sort(list, function(a, b) return less(a, b, is_root) end)
            return
        end
        local tmp = {}
        local width = 1
        while width < n do
            local i = 1
            while i <= n do
                local mid = i + width - 1
                if mid > n then mid = n end
                local hi = i + width * 2 - 1
                if hi > n then hi = n end
                local l = i
                local r = mid + 1
                local k = i
                while l <= mid and r <= hi do
                    if less(list[l], list[r], is_root) then
                        tmp[k] = list[l]
                        l += 1
                    else
                        tmp[k] = list[r]
                        r += 1
                    end
                    k += 1
                end
                while l <= mid do
                    tmp[k] = list[l]
                    l += 1
                    k += 1
                end
                while r <= hi do
                    tmp[k] = list[r]
                    r += 1
                    k += 1
                end
                i += width * 2
            end
            for j = 1, n do list[j] = tmp[j] end
            width *= 2
            checkpoint()
        end
    end

    for i = 1, #nodes do
        local list = children[i]
        if #list > 1 then merge_sort(list, i == root_idx) end
        if (i % 63) == 0 then checkpoint() end
    end

    local out = {}
    local count = 0
    local function emit(idx, parent_out)
        if count >= MAX_NODES then
            truncated = true
            return
        end
        local n = nodes[idx]
        count += 1
        local my = count
        out[my] = { n.name, n.cls, parent_out, n.inst, n.id }
        local kids = children[idx]
        for j = 1, #kids do
            if count >= MAX_NODES then
                truncated = true
                break
            end
            emit(kids[j], my)
        end
        if (count % 63) == 0 then checkpoint() end
    end
    emit(root_idx, 0)
    return out, truncated
end

local co = coroutine.create(worker)
return function()
    local ok, first, second = coroutine.resume(co)
    if not ok then error(first, 0) end
    if coroutine.status(co) == "dead" then
        return first, second
    end
    return nil
end
