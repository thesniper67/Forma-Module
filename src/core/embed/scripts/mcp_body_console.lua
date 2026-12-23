
local args = ...
local c = ensureConsole()
local since = tonumber(args.since) or 0
local limit = math.clamp(tonumber(args.limit) or 100, 1, 500)
local needle = args.contains and string.lower(tostring(args.contains)) or nil
local sel = {}
for _, e in ipairs(c.items) do
    if e.seq > since and (not needle or string.find(string.lower(e.text), needle, 1, true)) then
        sel[#sel + 1] = e
    end
end
local start = math.max(1, #sel - limit + 1)
local out = {}
for i = start, #sel do out[#out + 1] = sel[i] end
return { entries = out, latest_seq = c.seq, dropped = start - 1 }
