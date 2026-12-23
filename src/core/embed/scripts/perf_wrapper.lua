
local fn, id, beginFn, endFn = ...
return function(...)
    beginFn(id)
    local args = table.pack(...)
    local results = table.pack(xpcall(function()
        return fn(table.unpack(args, 1, args.n))
    end, function(err)
        return err
    end))
    endFn(id)
    if not results[1] then
        error(results[2], 0)
    end
    return table.unpack(results, 2, results.n)
end
