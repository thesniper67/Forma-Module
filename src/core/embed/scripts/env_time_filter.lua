
do
    local genv = getgenv()
    local MONTH_SEC = 30.436875 * 86400
    local YEAR_SEC = 365.2425 * 86400

    -- Duration values are nanoseconds internally, like the reference
    -- implementation: unit conversions round at the nanosecond.
    local DurationMT = {}
    local function durationNew(ns)
        return setmetatable({ _ns = ns }, DurationMT)
    end
    local function checkNumber(v, fname)
        if type(v) ~= "number" then error(fname .. " expects a number", 3) end
        return v
    end
    local Duration = {}
    Duration.FromNanoseconds = function(v) return durationNew(checkNumber(v, "Duration.FromNanoseconds")) end
    Duration.FromMicroseconds = function(v) return durationNew(checkNumber(v, "Duration.FromMicroseconds") * 1e3) end
    Duration.FromMilliseconds = function(v) return durationNew(checkNumber(v, "Duration.FromMilliseconds") * 1e6) end
    Duration.FromSeconds = function(v) return durationNew(checkNumber(v, "Duration.FromSeconds") * 1e9) end
    Duration.FromMinutes = function(v) return durationNew(checkNumber(v, "Duration.FromMinutes") * 60e9) end
    Duration.FromHours = function(v) return durationNew(checkNumber(v, "Duration.FromHours") * 3600e9) end
    Duration.FromDays = function(v) return durationNew(checkNumber(v, "Duration.FromDays") * 86400e9) end
    Duration.FromMonths = function(v) return durationNew(checkNumber(v, "Duration.FromMonths") * MONTH_SEC * 1e9) end
    Duration.FromYears = function(v) return durationNew(checkNumber(v, "Duration.FromYears") * YEAR_SEC * 1e9) end
    Duration.TimeSinceEpoch = function() return durationNew(tick() * 1e9) end
    DurationMT.__index = function(self, k)
        local ns = rawget(self, "_ns")
        if ns == nil then return nil end
        if k == "Nanoseconds" then return ns
        elseif k == "Microseconds" then return ns / 1e3
        elseif k == "Milliseconds" then return ns / 1e6
        elseif k == "Seconds" then return ns / 1e9
        elseif k == "Minutes" then return ns / 60e9
        elseif k == "Hours" then return ns / 3600e9
        elseif k == "Days" then return ns / 86400e9
        elseif k == "Months" then return ns / (MONTH_SEC * 1e9)
        elseif k == "Years" then return ns / (YEAR_SEC * 1e9)
        end
        return nil
    end
    DurationMT.__tostring = function(self) return "Duration(" .. tostring((rawget(self, "_ns") or 0) / 1e9) .. "s)" end
    DurationMT.__eq = function(a, b) return type(b) == "table" and rawget(a, "_ns") == rawget(b, "_ns") end
    DurationMT.__lt = function(a, b) return rawget(a, "_ns") < rawget(b, "_ns") end
    DurationMT.__le = function(a, b) return rawget(a, "_ns") <= rawget(b, "_ns") end
    DurationMT.__add = function(a, b) return durationNew(rawget(a, "_ns") + rawget(b, "_ns")) end
    DurationMT.__sub = function(a, b) return durationNew(rawget(a, "_ns") - rawget(b, "_ns")) end

    local StopwatchMethods = {}
    local StopwatchMT = {}
    local function stopwatchElapsed(self)
        local acc = rawget(self, "_accum") or 0
        if rawget(self, "_running") then
            acc = acc + (tick() - (rawget(self, "_startedAt") or tick())) * 1e9
        end
        return durationNew(acc)
    end
    function StopwatchMethods.Start(self)
        if not rawget(self, "_running") then
            rawset(self, "_startedAt", tick())
            rawset(self, "_running", true)
        end
    end
    function StopwatchMethods.Stop(self)
        if rawget(self, "_running") then
            rawset(self, "_accum", (rawget(self, "_accum") or 0) + (tick() - rawget(self, "_startedAt")) * 1e9)
            rawset(self, "_running", false)
            rawset(self, "_startedAt", nil)
        end
    end
    function StopwatchMethods.Reset(self)
        rawset(self, "_accum", 0)
        if rawget(self, "_running") then rawset(self, "_startedAt", tick()) end
    end
    StopwatchMT.__index = function(self, k)
        if k == "ElapsedTime" then return stopwatchElapsed(self) end
        return StopwatchMethods[k]
    end
    StopwatchMT.__tostring = function() return "Stopwatch" end
    local Stopwatch = {
        new = function()
            return setmetatable({ _accum = 0, _running = false, _startedAt = nil }, StopwatchMT)
        end,
    }

    local TimerMT = {}
    local function timerSchedule(self)
        local gen = (rawget(self, "_gen") or 0) + 1
        rawset(self, "_gen", gen)
        if not rawget(self, "_enabled") then return end
        local interval = rawget(self, "_intervalSec") or 1
        local startedAt = tick()
        rawset(self, "_startedAt", startedAt)
        rawset(self, "_deadline", startedAt + interval)
        task.delay(interval, function()
            if rawget(self, "_gen") ~= gen or not rawget(self, "_enabled") then return end
            rawset(self, "_lastElapsedSec", tick() - startedAt)
            local sig = rawget(self, "_onElapsed")
            if sig then sig:Fire() end
            local count = rawget(self, "_count")
            if count ~= nil and count >= 0 then
                count = count - 1
                rawset(self, "_count", count)
                if count <= 0 then
                    rawset(self, "_enabled", false)
                    rawset(self, "_gen", gen + 1)
                    rawset(self, "_deadline", nil)
                    return
                end
            end
            timerSchedule(self)
        end)
    end
    TimerMT.__index = function(self, k)
        if k == "Enabled" then return rawget(self, "_enabled") and true or false
        elseif k == "Interval" then return durationNew((rawget(self, "_intervalSec") or 1) * 1e9)
        elseif k == "RepetitionCount" then return rawget(self, "_count")
        elseif k == "TimeLeft" then
            if not rawget(self, "_enabled") then return durationNew(0) end
            local d = (rawget(self, "_deadline") or tick()) - tick()
            if d < 0 then d = 0 end
            return durationNew(d * 1e9)
        elseif k == "LastElapsed" then return durationNew((rawget(self, "_lastElapsedSec") or 0) * 1e9)
        elseif k == "OnElapsed" then return rawget(self, "_onElapsed")
        end
        return nil
    end
    TimerMT.__newindex = function(self, k, v)
        if k == "Enabled" then
            if type(v) ~= "boolean" then error("Timer.Enabled must be a boolean", 2) end
            rawset(self, "_enabled", v)
            if v then
                timerSchedule(self)
            else
                rawset(self, "_gen", (rawget(self, "_gen") or 0) + 1)
                rawset(self, "_deadline", nil)
            end
        elseif k == "Interval" then
            if type(v) ~= "table" or getmetatable(v) ~= DurationMT then
                error("Timer.Interval must be a Duration", 2)
            end
            local sec = (rawget(v, "_ns") or 0) / 1e9
            if sec ~= sec or sec <= 0 or sec == math.huge then
                error("Timer.Interval must be finite and greater than zero", 2)
            end
            rawset(self, "_intervalSec", sec)
            if rawget(self, "_enabled") then timerSchedule(self) end
        elseif k == "RepetitionCount" then
            if type(v) ~= "number" then error("Timer.RepetitionCount must be a number", 2) end
            rawset(self, "_count", math.floor(v))
            if rawget(self, "_enabled") and rawget(self, "_count") == 0 then
                rawset(self, "_enabled", false)
                rawset(self, "_gen", (rawget(self, "_gen") or 0) + 1)
                rawset(self, "_deadline", nil)
            end
        else
            rawset(self, k, v)
        end
    end
    TimerMT.__tostring = function() return "Timer" end
    local Timer = {
        new = function()
            local self = setmetatable({}, TimerMT)
            rawset(self, "_enabled", false)
            rawset(self, "_intervalSec", 1)
            rawset(self, "_count", -1)
            rawset(self, "_lastElapsedSec", 0)
            rawset(self, "_gen", 0)
            rawset(self, "_onElapsed", Signal.new())
            return self
        end,
    }

    local FilterMT = { __tostring = function(self) return rawget(self, "_kind") or "Filter" end }
    local function newFilter(kind, data)
        local f = { _kind = kind }
        if data then for k, v in pairs(data) do f[k] = v end end
        return setmetatable(f, FilterMT)
    end
    local function needInt(v, fname)
        if type(v) ~= "number" or math.floor(v) ~= v then error(fname .. " expects an integer", 3) end
        return v
    end
    local function needStr(v, fname)
        if type(v) ~= "string" then error(fname .. " expects a string", 3) end
        return v
    end
    local function needIndex(idx, fname)
        needInt(idx, fname)
        if idx < 1 then error(fname .. " expects an index >= 1", 3) end
        return idx
    end
    local function listCopy(filters, fname)
        if filters ~= nil and type(filters) ~= "table" then error(fname .. " expects a table of filters", 3) end
        local list = {}
        if filters then for i = 1, #filters do list[i] = filters[i] end end
        return list
    end
    local AllFilter = { new = function(filters) return newFilter("AllFilter", { _list = listCopy(filters, "AllFilter.new") }) end }
    local AnyFilter = { new = function(filters) return newFilter("AnyFilter", { _list = listCopy(filters, "AnyFilter.new") }) end }
    local ArgCountFilter = { new = function(n) return newFilter("ArgCountFilter", { _count = needInt(n, "ArgCountFilter.new") }) end }
    local ArgumentFilter = { new = function(idx, val) return newFilter("ArgumentFilter", { _index = needIndex(idx, "ArgumentFilter.new"), _value = val }) end }
    local CallerFilter = { new = function(invert)
        if type(invert) ~= "boolean" then error("CallerFilter.new expects a boolean", 2) end
        return newFilter("CallerFilter", { _invert = invert })
    end }
    local InstanceNameFilter = { new = function(idx, name) return newFilter("InstanceNameFilter", { _index = needIndex(idx, "InstanceNameFilter.new"), _name = needStr(name, "InstanceNameFilter.new") }) end }
    local InstanceTypeFilter = { new = function(idx, cls) return newFilter("InstanceTypeFilter", { _index = needIndex(idx, "InstanceTypeFilter.new"), _class = needStr(cls, "InstanceTypeFilter.new") }) end }
    local NamecallFilter = { new = function(method) return newFilter("NamecallFilter", { _method = needStr(method, "NamecallFilter.new") }) end }
    local NotFilter = { new = function(target)
        if type(target) ~= "function" and not (type(target) == "table" and rawget(target, "_kind") ~= nil) then
            error("NotFilter.new expects a filter", 2)
        end
        return newFilter("NotFilter", { _target = target })
    end }
    local TypeFilter = { new = function(idx, typeName) return newFilter("TypeFilter", { _index = needIndex(idx, "TypeFilter.new"), _typeName = needStr(typeName, "TypeFilter.new") }) end }
    local UserdataTypeFilter = { new = function(idx, ud)
        if type(ud) ~= "userdata" then error("UserdataTypeFilter.new expects a userdata value", 2) end
        return newFilter("UserdataTypeFilter", { _index = needIndex(idx, "UserdataTypeFilter.new"), _udType = typeof(ud) })
    end }

    local evaluateFilter
    evaluateFilter = function(filter, callerFn, ...)
        local argc = select("#", ...)
        if type(filter) == "function" then return filter(...) and true or false end
        if type(filter) ~= "table" then return false end
        local kind = rawget(filter, "_kind")
        if kind == "AllFilter" then
            local l = rawget(filter, "_list")
            for i = 1, #l do if not evaluateFilter(l[i], callerFn, ...) then return false end end
            return true
        elseif kind == "AnyFilter" then
            local l = rawget(filter, "_list")
            for i = 1, #l do if evaluateFilter(l[i], callerFn, ...) then return true end end
            return false
        elseif kind == "ArgCountFilter" then
            return argc == rawget(filter, "_count")
        elseif kind == "ArgumentFilter" then
            local idx = rawget(filter, "_index")
            if idx > argc then return false end
            return select(idx, ...) == rawget(filter, "_value")
        elseif kind == "CallerFilter" then
            local mine = callerFn ~= nil and isexecutorclosure(callerFn) and true or false
            if rawget(filter, "_invert") then return not mine end
            return mine
        elseif kind == "InstanceNameFilter" then
            local idx = rawget(filter, "_index")
            if idx > argc then return false end
            local a = select(idx, ...)
            return typeof(a) == "Instance" and a.Name == rawget(filter, "_name")
        elseif kind == "InstanceTypeFilter" then
            local idx = rawget(filter, "_index")
            if idx > argc then return false end
            local a = select(idx, ...)
            if typeof(a) ~= "Instance" then return false end
            local ok, res = pcall(function() return a:IsA(rawget(filter, "_class")) end)
            return ok and res == true
        elseif kind == "NamecallFilter" then
            if type(getnamecallmethod) ~= "function" then return false end
            return getnamecallmethod() == rawget(filter, "_method")
        elseif kind == "NotFilter" then
            return not evaluateFilter(rawget(filter, "_target"), callerFn, ...)
        elseif kind == "TypeFilter" then
            local idx = rawget(filter, "_index")
            if idx > argc then return false end
            return type(select(idx, ...)) == rawget(filter, "_typeName")
        elseif kind == "UserdataTypeFilter" then
            local idx = rawget(filter, "_index")
            if idx > argc then return false end
            local a = select(idx, ...)
            return type(a) == "userdata" and typeof(a) == rawget(filter, "_udType")
        end
        return false
    end
    local function getfilter(filter, original, filtered)
        if type(filter) ~= "function" and not (type(filter) == "table" and rawget(filter, "_kind") ~= nil) then
            error("getfilter expects a filter", 2)
        end
        if type(original) ~= "function" then error("getfilter expects original to be a function", 2) end
        if type(filtered) ~= "function" then error("getfilter expects filtered to be a function", 2) end
        return function(...)
            local callerFn = debug.info(2, "f")
            if evaluateFilter(filter, callerFn, ...) then return filtered(...) end
            return original(...)
        end
    end

    genv.Duration = Duration
    genv.Stopwatch = Stopwatch
    genv.Timer = Timer
    genv.AllFilter = AllFilter
    genv.AnyFilter = AnyFilter
    genv.ArgCountFilter = ArgCountFilter
    genv.ArgumentFilter = ArgumentFilter
    genv.CallerFilter = CallerFilter
    genv.InstanceNameFilter = InstanceNameFilter
    genv.InstanceTypeFilter = InstanceTypeFilter
    genv.NamecallFilter = NamecallFilter
    genv.NotFilter = NotFilter
    genv.TypeFilter = TypeFilter
    genv.UserdataTypeFilter = UserdataTypeFilter
    genv.getfilter = getfilter
    genv.get_filter = getfilter
end
