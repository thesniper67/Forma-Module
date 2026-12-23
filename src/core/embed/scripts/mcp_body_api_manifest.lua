
local args = ...
local genv = (getgenv and getgenv()) or _G
local build = nil
if type(getbuildinfo) == "function" then
    local ok, info = pcall(getbuildinfo)
    if ok and type(info) == "table" then build = info end
end
local filter = args.filter and string.lower(tostring(args.filter)) or nil
local includeTables = args.include_tables ~= false
local includeMembers = args.include_members ~= false
local function matches(path)
    return not filter or string.find(string.lower(path), filter, 1, true) ~= nil
end
local functions = {}
local tables = {}
local meta = {}
if type(__forma_api_meta) == "function" then
    local ok, value = pcall(__forma_api_meta)
    if ok and type(value) == "table" then meta = value end
end
for name, value in pairs(genv) do
    if type(name) == "string" and string.sub(name, 1, 2) ~= "__" then
        local tv = typeof(value)
        if tv == "function" then
            if matches(name) then functions[#functions + 1] = name end
        elseif tv == "table" and includeTables then
            local members = {}
            if includeMembers then
                pcall(function()
                    for key, member in pairs(value) do
                        if type(key) == "string" and string.sub(key, 1, 2) ~= "__" and typeof(member) == "function" then
                            members[#members + 1] = key
                        end
                    end
                end)
                table.sort(members)
            end
            if matches(name) then tables[name] = members end
        end
    end
end
table.sort(functions)
local names = {}
for name in pairs(tables) do names[#names + 1] = name end
table.sort(names)
local ordered = {}
for _, name in ipairs(names) do ordered[name] = tables[name] end
local function describe(key)
    local info = meta[key]
    if type(info) == "table" then
        return { signature = info.signature or "", description = info.description or "" }
    end
    return nil
end
local function_details = {}
for _, name in ipairs(functions) do
    local detail = describe(name) or { signature = name .. "(...)", description = "" }
    detail.name = name
    function_details[#function_details + 1] = detail
end
local table_details = {}
for _, tableName in ipairs(names) do
    local members = {}
    for _, member in ipairs(tables[tableName]) do
        local detail = describe(tableName .. "." .. member) or { signature = tableName .. "." .. member .. "(...)", description = "" }
        detail.name = member
        members[#members + 1] = detail
    end
    table_details[tableName] = members
end
local documented = 0
for _, detail in ipairs(function_details) do
    if detail.description ~= "" then documented = documented + 1 end
end
return {
    executor = build,
    functions = functions,
    tables = ordered,
    function_details = function_details,
    table_details = table_details,
    function_count = #functions,
    table_count = #names,
    documented_count = documented,
}
