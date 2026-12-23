
local args = ...
local root, err = resolve(args.path)
if not root then return { error = err } end
local maxDepth = math.clamp(tonumber(args.depth) or 1, 1, 6)
local perNode = math.clamp(tonumber(args.max_children) or 100, 1, 500)
local budget = 2000
local function walk(inst, depth)
    local kids = inst:GetChildren()
    local node = { name = inst.Name, class = inst.ClassName, child_count = #kids }
    if depth < maxDepth and #kids > 0 then
        node.children = {}
        for i, k in ipairs(kids) do
            if i > perNode or budget <= 0 then
                node.truncated = true
                break
            end
            budget -= 1
            node.children[#node.children + 1] = walk(k, depth + 1)
        end
    end
    return node
end
return { path = pathOf(root), tree = walk(root, 0), budget_exhausted = budget <= 0 }
