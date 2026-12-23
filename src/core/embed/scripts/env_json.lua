
do
    local genv = getgenv()
    local NULLVAL = setmetatable({}, { __tostring = function() return "null" end })
    local ArrayMT = { __jsonKind = "array" }
    local ObjectMT = { __jsonKind = "object" }
    local orders = setmetatable({}, { __mode = "k" })
    local function orderedKeys(t)
        local out = {}
        local seen = {}
        local order = orders[t]
        if order then
            for i = 1, #order do
                local k = order[i]
                if not seen[k] and rawget(t, k) ~= nil then
                    seen[k] = true
                    out[#out + 1] = k
                end
            end
        end
        for k in pairs(t) do
            if not seen[k] then
                seen[k] = true
                out[#out + 1] = k
            end
        end
        return out
    end
    local json = { null = NULLVAL }

    local function clampDepth(v)
        if type(v) ~= "number" then return 512 end
        v = math.floor(v)
        if v < 1 then return 1 end
        if v > 4096 then return 4096 end
        return v
    end
    local function kindOf(t)
        if type(t) ~= "table" then return nil end
        local mt = getmetatable(t)
        local k = mt and rawget(mt, "__jsonKind")
        if k == "array" or k == "object" then return k end
        local n = 0
        for key in pairs(t) do
            if type(key) ~= "number" or math.floor(key) ~= key or key < 1 then return "object" end
            if key > n then n = key end
        end
        if n == 0 then return "object" end
        for i = 1, n do if rawget(t, i) == nil then return "object" end end
        return "array"
    end
    local function escapeStr(s)
        local out = {}
        for i = 1, #s do
            local b = string.byte(s, i)
            if b == 34 then out[#out + 1] = '\\"'
            elseif b == 92 then out[#out + 1] = "\\\\"
            elseif b == 8 then out[#out + 1] = "\\b"
            elseif b == 12 then out[#out + 1] = "\\f"
            elseif b == 10 then out[#out + 1] = "\\n"
            elseif b == 13 then out[#out + 1] = "\\r"
            elseif b == 9 then out[#out + 1] = "\\t"
            elseif b < 32 then out[#out + 1] = string.format("\\u%04x", b)
            else out[#out + 1] = string.char(b) end
        end
        return table.concat(out)
    end
    local function utf8FromCp(cp)
        if cp < 0x80 then return string.char(cp)
        elseif cp < 0x800 then return string.char(0xC0 + (cp // 64), 0x80 + (cp % 64))
        elseif cp < 0x10000 then return string.char(0xE0 + (cp // 4096), 0x80 + ((cp // 64) % 64), 0x80 + (cp % 64))
        else return string.char(0xF0 + (cp // 262144), 0x80 + ((cp // 4096) % 64), 0x80 + ((cp // 64) % 64), 0x80 + (cp % 64)) end
    end

    local function parseJSON(text, opts)
        local len = #text
        local pos = 1
        local function err(msg)
            error({ msg = msg, pos = pos }, 0)
        end
        local function peek()
            if pos > len then return nil end
            return string.byte(text, pos)
        end
        local function skipWs()
            while pos <= len do
                local b = string.byte(text, pos)
                if b == 32 or b == 9 or b == 10 or b == 13 then pos = pos + 1 else break end
            end
        end
        local function parseString()
            pos = pos + 1
            local out = {}
            while true do
                if pos > len then err("unterminated string") end
                local b = string.byte(text, pos)
                if b == 34 then
                    pos = pos + 1
                    return table.concat(out)
                elseif b == 92 then
                    pos = pos + 1
                    if pos > len then err("unterminated escape") end
                    local e = string.byte(text, pos)
                    pos = pos + 1
                    local ch = string.char(e)
                    if ch == '"' then out[#out + 1] = '"'
                    elseif ch == "\\" then out[#out + 1] = "\\"
                    elseif ch == "/" then out[#out + 1] = "/"
                    elseif ch == "b" then out[#out + 1] = string.char(8)
                    elseif ch == "f" then out[#out + 1] = string.char(12)
                    elseif ch == "n" then out[#out + 1] = string.char(10)
                    elseif ch == "r" then out[#out + 1] = string.char(13)
                    elseif ch == "t" then out[#out + 1] = string.char(9)
                    elseif ch == "u" then
                        local function hex4()
                            if pos + 3 > len then err("invalid unicode escape") end
                            local h = string.sub(text, pos, pos + 3)
                            if not string.match(h, "^%x%x%x%x$") then err("invalid unicode escape") end
                            pos = pos + 4
                            return tonumber(h, 16)
                        end
                        local cp = hex4()
                        if cp >= 0xD800 and cp <= 0xDBFF then
                            if string.byte(text, pos) == 92 and string.byte(text, pos + 1) == 117 then
                                pos = pos + 2
                                local lo = hex4()
                                if lo < 0xDC00 or lo > 0xDFFF then err("invalid surrogate pair") end
                                cp = 0x10000 + (cp - 0xD800) * 0x400 + (lo - 0xDC00)
                            else
                                err("unpaired surrogate")
                            end
                        elseif cp >= 0xDC00 and cp <= 0xDFFF then
                            err("unpaired surrogate")
                        end
                        out[#out + 1] = utf8FromCp(cp)
                    else
                        err("invalid escape")
                    end
                elseif b < 32 then
                    err("unescaped control character in string")
                else
                    out[#out + 1] = string.char(b)
                    pos = pos + 1
                end
            end
        end
        local parseValue
        parseValue = function(depth)
            if depth > opts.maxDepth then err("maximum depth exceeded") end
            skipWs()
            local b = peek()
            if b == nil then err("unexpected end of input") end
            local c = string.char(b)
            if c == '"' then
                return parseString()
            elseif c == "{" then
                pos = pos + 1
                local t = setmetatable({}, ObjectMT)
                local order = {}
                local seenKeys = {}
                skipWs()
                if peek() == 125 then
                    pos = pos + 1
                    orders[t] = order
                    return t
                end
                while true do
                    skipWs()
                    if peek() ~= 34 then err("expected string key") end
                    local k = parseString()
                    if not seenKeys[k] then
                        seenKeys[k] = true
                        order[#order + 1] = k
                    end
                    skipWs()
                    if peek() ~= 58 then err("expected ':'") end
                    pos = pos + 1
                    t[k] = parseValue(depth + 1)
                    skipWs()
                    local nb = peek()
                    if nb == 44 then pos = pos + 1
                    elseif nb == 125 then pos = pos + 1 break
                    else err("expected ',' or '}'") end
                end
                orders[t] = order
                return t
            elseif c == "[" then
                pos = pos + 1
                local t = setmetatable({}, ArrayMT)
                skipWs()
                if peek() == 93 then pos = pos + 1 return t end
                local i = 0
                while true do
                    i = i + 1
                    local v = parseValue(depth + 1)
                    if v == nil then
                        t[i] = NULLVAL
                    else
                        t[i] = v
                    end
                    skipWs()
                    local nb = peek()
                    if nb == 44 then pos = pos + 1
                    elseif nb == 93 then pos = pos + 1 break
                    else err("expected ',' or ']'") end
                end
                return t
            elseif c == "t" then
                if string.sub(text, pos, pos + 3) == "true" then pos = pos + 4 return true end
                err("invalid literal")
            elseif c == "f" then
                if string.sub(text, pos, pos + 4) == "false" then pos = pos + 5 return false end
                err("invalid literal")
            elseif c == "n" then
                if string.sub(text, pos, pos + 3) == "null" then
                    pos = pos + 4
                    if opts.useNull then return NULLVAL end
                    return nil
                end
                err("invalid literal")
            elseif c == "-" or (b >= 48 and b <= 57) then
                local start = pos
                if peek() == 45 then pos = pos + 1 end
                local first = peek()
                if first == nil then err("invalid number") end
                if first == 48 then
                    pos = pos + 1
                elseif first >= 49 and first <= 57 then
                    while pos <= len do
                        local d = string.byte(text, pos)
                        if d < 48 or d > 57 then break end
                        pos = pos + 1
                    end
                else
                    err("invalid number")
                end
                if peek() == 46 then
                    pos = pos + 1
                    local d = peek()
                    if d == nil or d < 48 or d > 57 then err("invalid number") end
                    while pos <= len do
                        local dd = string.byte(text, pos)
                        if dd < 48 or dd > 57 then break end
                        pos = pos + 1
                    end
                end
                local eb = peek()
                if eb == 101 or eb == 69 then
                    pos = pos + 1
                    local sb = peek()
                    if sb == 43 or sb == 45 then pos = pos + 1 end
                    local d = peek()
                    if d == nil or d < 48 or d > 57 then err("invalid number") end
                    while pos <= len do
                        local dd = string.byte(text, pos)
                        if dd < 48 or dd > 57 then break end
                        pos = pos + 1
                    end
                end
                return tonumber(string.sub(text, start, pos - 1))
            end
            err("unexpected character")
        end
        skipWs()
        local v = parseValue(1)
        skipWs()
        if pos <= len then err("trailing characters") end
        return v
    end

    local function decodeOpts(o)
        if o == nil then return { useNull = true, maxDepth = 512 } end
        if type(o) == "boolean" then return { useNull = o, maxDepth = 512 } end
        if type(o) ~= "table" then error("decode options must be a boolean or table", 3) end
        local useNull = o.useNull
        if useNull == nil then useNull = true elseif type(useNull) ~= "boolean" then error("useNull must be a boolean", 3) end
        return { useNull = useNull, maxDepth = clampDepth(o.maxDepth) }
    end
    local function checkJsonString(v, fname)
        if type(v) ~= "string" then error(fname .. " expects a string", 3) end
        return v
    end
    local function parseProtected(text, opts)
        local ok, a = pcall(parseJSON, text, opts)
        if ok then return true, a end
        if type(a) == "table" and a.msg then return false, nil, a.msg, a.pos end
        return false, nil, tostring(a), 1
    end


    local function encodeOpts(o, forcePretty)
        local r = { pretty = false, indent = "  ", sortKeys = false, emptyTableAsArray = false, errorOnUnsupported = false, invalidNull = false, maxDepth = 512 }
        if o == nil then
        elseif type(o) == "boolean" then
            r.pretty = o
        elseif type(o) == "number" then
            r.pretty = true
            local n = math.floor(o)
            if n < 0 then n = 0 elseif n > 16 then n = 16 end
            r.indent = string.rep(" ", n)
        elseif type(o) == "string" then
            r.pretty = true
            r.indent = string.sub(o, 1, 32)
        elseif type(o) == "table" then
            if o.pretty ~= nil then r.pretty = o.pretty and true or false end
            if o.sortKeys ~= nil then r.sortKeys = o.sortKeys and true or false end
            if o.emptyTableAsArray ~= nil then r.emptyTableAsArray = o.emptyTableAsArray and true or false end
            if o.errorOnUnsupported ~= nil then r.errorOnUnsupported = o.errorOnUnsupported and true or false end
            if o.encodeInvalidNumbersAsNull ~= nil then r.invalidNull = o.encodeInvalidNumbersAsNull and true or false end
            if o.indent ~= nil then
                if type(o.indent) ~= "string" then error("indent must be a string", 3) end
                r.indent = string.sub(o.indent, 1, 32)
            end
            r.maxDepth = clampDepth(o.maxDepth)
        else
            error("encode options must be boolean, number, string, or table", 3)
        end
        if forcePretty then r.pretty = true end
        return r
    end

    local encodeValue
    encodeValue = function(v, opts, depth, level, active)
        if depth > opts.maxDepth then error("maximum depth exceeded", 0) end
        if v == NULLVAL then return "null" end
        local tv = type(v)
        if tv == "nil" then
            return "null"
        elseif tv == "boolean" then
            return tostring(v)
        elseif tv == "number" then
            if v ~= v or v == math.huge or v == -math.huge then
                if opts.invalidNull then return "null" end
                error("cannot encode NaN or infinite number", 0)
            end
            if v == math.floor(v) and math.abs(v) < 9007199254740992 then return string.format("%d", v) end
            return tostring(v)
        elseif tv == "string" then
            return '"' .. escapeStr(v) .. '"'
        elseif tv == "table" then
            if active[v] then error("cycle detected", 0) end
            local kind = kindOf(v)
            local count = 0
            for _ in pairs(v) do count = count + 1 end
            local asArray = kind == "array" or (count == 0 and opts.emptyTableAsArray)
            active[v] = true
            local result
            if asArray then
                local parts = {}
                for i = 1, #v do parts[#parts + 1] = encodeValue(rawget(v, i), opts, depth + 1, level + 1, active) end
                if opts.pretty and #parts > 0 then
                    local inner = string.rep(opts.indent, level + 1)
                    local outer = string.rep(opts.indent, level)
                    result = "[\n" .. inner .. table.concat(parts, ",\n" .. inner) .. "\n" .. outer .. "]"
                else
                    result = "[" .. table.concat(parts, ",") .. "]"
                end
            else
                local keys = orderedKeys(v)
                if opts.sortKeys then table.sort(keys, function(a, b) return tostring(a) < tostring(b) end) end
                local parts = {}
                for _, k in ipairs(keys) do
                    local ks
                    if type(k) == "string" then ks = '"' .. escapeStr(k) .. '"'
                    elseif type(k) == "number" then ks = '"' .. escapeStr(tostring(k)) .. '"'
                    else error("object keys must be strings or numbers", 0) end
                    local val = rawget(v, k)
                    if val == nil then val = v[k] end
                    parts[#parts + 1] = ks .. (opts.pretty and ": " or ":") .. encodeValue(val, opts, depth + 1, level + 1, active)
                end
                if opts.pretty and #parts > 0 then
                    local inner = string.rep(opts.indent, level + 1)
                    local outer = string.rep(opts.indent, level)
                    result = "{\n" .. inner .. table.concat(parts, ",\n" .. inner) .. "\n" .. outer .. "}"
                else
                    result = "{" .. table.concat(parts, ",") .. "}"
                end
            end
            active[v] = nil
            return result
        end
        if opts.errorOnUnsupported then error("unsupported type: " .. tv, 0) end
        return "null"
    end
    local function encodeImpl(v, o, forcePretty)
        return encodeValue(v, encodeOpts(o, forcePretty), 1, 0, {})
    end

    json.decode = function(text, o)
        checkJsonString(text, "json.decode")
        local opts = decodeOpts(o)
        local ok, v, msg, p = parseProtected(text, opts)
        if ok then return v end
        error(msg .. " at position " .. tostring(p), 0)
    end
    json.parse = json.decode
    local function tryDecodeImpl(fname, text, options)
        checkJsonString(text, fname)
        local opts = decodeOpts(options)
        local ok, v, msg, p = parseProtected(text, opts)
        if ok then return true, v end
        return false, nil, fname .. ": " .. msg .. " at position " .. tostring(p), p
    end
    json.tryDecode = function(text, options) return tryDecodeImpl("json.tryDecode", text, options) end
    json.decodeSafe = function(text, options) return tryDecodeImpl("json.decodeSafe", text, options) end
    json.validate = function(text, o)
        checkJsonString(text, "json.validate")
        local opts = decodeOpts(o)
        local ok, v, msg, p = parseProtected(text, opts)
        if ok then return true end
        return false, "json.validate: " .. msg .. " at position " .. tostring(p), p
    end
    json.encode = function(v, o) return encodeImpl(v, o, false) end
    json.stringify = json.encode
    json.encodePretty = function(v, o) return encodeImpl(v, o, true) end
    json.pretty = json.encodePretty
    json.clone = function(v, o)
        local text = encodeImpl(v, o, false)
        return json.decode(text, { useNull = true, maxDepth = 4096 })
    end
    json.format = function(text, encOpts, decOpts)
        checkJsonString(text, "json.format")
        local v = json.decode(text, decOpts)
        return encodeImpl(v, encOpts, true)
    end
    json.minify = function(text, decOpts)
        checkJsonString(text, "json.minify")
        local v = json.decode(text, decOpts)
        return encodeImpl(v, nil, false)
    end
    json.array = function(src)
        local t = setmetatable({}, ArrayMT)
        if src == nil then return t end
        if type(src) ~= "table" then error("json.array expects a table", 2) end
        for i = 1, #src do t[i] = rawget(src, i) end
        return t
    end
    json.object = function(src)
        local t = setmetatable({}, ObjectMT)
        if src == nil then return t end
        if type(src) ~= "table" then error("json.object expects a table", 2) end
        for k, v in pairs(src) do t[k] = v end
        return t
    end
    json.isArray = function(v) return kindOf(v) == "array" end
    json.isObject = function(v) return kindOf(v) == "object" end
    json.isNull = function(v) return v == NULLVAL end
    json.type = function(...)
        if select("#", ...) == 0 then return "no value" end
        local v = ...
        if v == NULLVAL then return "null" end
        if type(v) == "table" then return kindOf(v) end
        return type(v)
    end
    json.escape = function(s)
        checkJsonString(s, "json.escape")
        return escapeStr(s)
    end
    json.quote = function(s)
        checkJsonString(s, "json.quote")
        return '"' .. escapeStr(s) .. '"'
    end
    json.unescape = function(s)
        checkJsonString(s, "json.unescape")
        local text = s
        if string.sub(s, 1, 1) ~= '"' then text = '"' .. s .. '"' end
        local ok, v, msg, p = parseProtected(text, { useNull = true, maxDepth = 512 })
        if ok then return v end
        error(msg .. " at position " .. tostring(p), 0)
    end
    json.keys = function(t)
        if type(t) ~= "table" then error("json.keys expects a table", 2) end
        local out = setmetatable({}, ArrayMT)
        local keys = orderedKeys(t)
        for i = 1, #keys do out[i] = keys[i] end
        return out
    end
    json.values = function(t)
        if type(t) ~= "table" then error("json.values expects a table", 2) end
        local out = setmetatable({}, ArrayMT)
        local keys = orderedKeys(t)
        for i = 1, #keys do out[i] = rawget(t, keys[i]) end
        return out
    end
    json.getPath = function(obj, path, defaultValue)
        if type(obj) ~= "table" then error("json.getPath expects a table", 2) end
        local keys = {}
        if type(path) == "string" then
            for tok in string.gmatch(path, "[^%.]+") do keys[#keys + 1] = tok end
        elseif type(path) == "table" then
            for i = 1, #path do keys[#keys + 1] = path[i] end
        else
            error("json.getPath expects a string or table path", 2)
        end
        local cur = obj
        for _, k in ipairs(keys) do
            if type(cur) ~= "table" then return defaultValue end
            if type(k) == "string" and string.match(k, "^-?%d+$") then
                cur = rawget(cur, tonumber(k))
            else
                cur = cur[k]
            end
            if cur == nil then return defaultValue end
        end
        return cur
    end
    json.getpath = json.getPath

    genv.json = json
end
