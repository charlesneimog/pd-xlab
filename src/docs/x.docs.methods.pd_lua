local methods = pd.Class:new():register("x.docs.methods")
local doc = require("xlab_doc")
local json = require("dkjson")

-- ─────────────────────────────────────
local function argument_signature(arg)
	return (arg.name or "value") .. ":" .. (arg.type or "any")
end

-- ─────────────────────────────────────
local function rows(data)
	local items = {
		{ title = "Creation arguments", section = true },
	}
	for index, arg in ipairs(data.arguments or {}) do
		local title = index .. ". " .. argument_signature(arg)
		if arg.default ~= nil then
			local default = type(arg.default) == "table" and json.encode(arg.default) or tostring(arg.default)
			title = title .. " = " .. default
		end
		items[#items + 1] = { title = title, description = arg.description }
	end
	if #items == 1 then
		items[#items + 1] = { description = "None documented." }
	end

	items[#items + 1] = { title = "Methods (messages)", section = true }

	local documented = data.methods or {}
	local names = {}
	for name in pairs(documented) do
		names[#names + 1] = name
	end
	table.sort(names)

	if #names == 0 then
		items[#items + 1] = { description = "None documented." }
	end

	for _, name in ipairs(names) do
		local method = documented[name]
		if type(method) == "string" then
			method = { description = method }
		end

		local arguments = {}
		for _, arg in ipairs(method.arguments or {}) do
			arguments[#arguments + 1] = "<" .. argument_signature(arg) .. ">"
		end

		local detail
		if #arguments > 0 then
			detail = "Arguments: " .. table.concat(arguments, " ")
		end

		local description = method.description or ""
		if method.inlet then
			description = "Inlet " .. method.inlet .. "\n" .. description
		end
		items[#items + 1] = {
			title = name,
			detail = detail,
			description = description,
			indent = 10,
		}
	end
	return items
end

-- ─────────────────────────────────────
function methods:initialize(_, args)
	return doc.initialize(self, args, "Arguments and methods", rows, function(value)
		return value.title, value.description, false, {
			section = value.section,
			detail = value.detail,
			indent = value.indent,
		}
	end)
end

-- ─────────────────────────────────────
function methods:paint(g)
	doc.paint(self, g)
end
