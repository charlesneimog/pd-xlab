local methods = pd.Class:new():register("x.docs.methods")
local doc = require("xlab_doc")
local json = require("dkjson")

local function argument_signature(arg)
    return (arg.name or "value") .. ":" .. (arg.type or "any")
end

local function rows(data)
    local items = {}
    for _, arg in ipairs(data.arguments or {}) do
        local title = argument_signature(arg)
        if arg.default ~= nil then
            local default = type(arg.default) == "table" and json.encode(arg.default) or tostring(arg.default)
            title = title .. " = " .. default
        end
        items[#items + 1] = { title = title, description = arg.description }
    end

    local documented = data.methods or {}
    local names = {}
    for name in pairs(documented) do
        names[#names + 1] = name
    end
    table.sort(names)

    for _, name in ipairs(names) do
        local method = documented[name]
        if type(method) == "string" then
            method = { description = method }
        end

        local signature = name
        for _, arg in ipairs(method.arguments or {}) do
            signature = signature .. " <" .. argument_signature(arg) .. ">"
        end

        local description = method.description or ""
        if method.inlet then
            description = "Inlet " .. method.inlet .. "\n" .. description
        end
        items[#items + 1] = { title = signature, description = description }
    end
    return items
end

function methods:initialize(_, args)
    return doc.initialize(self, args, "Arguments and methods", rows, function(value)
        return value.title, value.description
    end)
end

function methods:paint(g)
    doc.paint(self, g)
end
