local methods = pd.Class:new():register("x.docs.methods")
local doc = require("xlab_doc")
local json = require("dkjson")

-- ─────────────────────────────────────
function methods:initialize(_, args)
	return doc.initialize(self, args, "Arguments and methods", function(data)
		return self:build_rows(data)
	end, function(value)
		return value.title, value.description, false, {
			section = value.section,
			detail = value.detail,
			indent = value.indent,
		}
	end)
end

-- ─────────────────────────────────────
function methods:argument_details(arg)
	local values = doc.value_details(arg)
	if arg.default == nil then
		return values
	end

	local default = type(arg.default) == "table" and json.encode(arg.default) or tostring(arg.default)
	local label = "default " .. default
	return values and values .. " (" .. label .. ")" or label
end

-- ─────────────────────────────────────
function methods:build_rows(data)
	local items = {
		{ title = "Creation arguments", section = true },
	}
	for index, arg in ipairs(data.arguments or {}) do
		local kind = (arg.type or "any") .. (arg.optional and ", optional" or "")
		items[#items + 1] = {
			title = ("%d. %s (%s)"):format(index, arg.name or "value", kind),
			detail = self:argument_details(arg),
			description = arg.description,
		}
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

		local signature = { name }
		local lines = { method.description or "" }
		for _, arg in ipairs(method.arguments or {}) do
			local argument_name = arg.name or "value"
			local placeholder = "<" .. argument_name .. ">"
			signature[#signature + 1] = arg.optional and "[" .. placeholder .. "]" or placeholder
			local detail = argument_name .. " (" .. (arg.type or "any") .. ")"
			local values = self:argument_details(arg)
			if values then
				detail = detail .. " · " .. values
			end
			if arg.description and arg.description ~= "" then
				detail = detail .. ". " .. arg.description
			end
			lines[#lines + 1] = detail
		end
		items[#items + 1] = {
			title = table.concat(signature, " "),
			detail = method.inlet and ("Inlet " .. method.inlet),
			description = table.concat(lines, "\n"),
			indent = 10,
		}
	end
	return items
end

-- ─────────────────────────────────────
function methods:paint(g)
	doc.paint(self, g)
end
