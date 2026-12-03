local methods = pd.Class:new():register("x.gui.methods")
local json_ok, json = pcall(require, "dkjson")

-- ─────────────────────────────────────
local function wrap(text, width, font_size)
	local limit = math.max(1, math.floor(width / (font_size * 0.65)))
	local lines = {}
	local line = ""
	for word in tostring(text or ""):gmatch("%S+") do
		if line ~= "" and #line + #word + 1 > limit then
			lines[#lines + 1] = line
			line = word
		else
			line = line == "" and word or line .. " " .. word
		end
	end

	if line ~= "" then
		lines[#lines + 1] = line
	end

	return lines
end

-- ─────────────────────────────────────
function methods:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	args = args or {}
	local object = args[1]
	self.width = math.max(120, math.floor(tonumber(args[2]) or 420))

	if type(object) ~= "string" then
		self:error("[x.gui.methods] Object name required")
		return false
	end

	if not json_ok then
		self:error("[x.gui.methods] dkjson.lua is required")
		return false
	end

	local directory = pd._canvaspath(self._object)
	pd.post(directory)
	local file = io.open(directory .. "/objects.json", "r")
	if not file then
		self:error("[x.gui.methods] Could not open objects.json")
		return false
	end

	local content = file:read("*a")
	file:close()

	local objects, _, err = json.decode(content)

	if err or type(objects) ~= "table" then
		self:error("[x.gui.methods] Invalid JSON: " .. tostring(err))
		return false
	end

	if type(objects[object]) ~= "table" then
		self:error("[x.gui.methods] Unknown object: " .. object)
		return false
	end

	local documented = objects[object].methods or {}
	local names = {}

	for name in pairs(documented) do
		names[#names + 1] = name
	end
	table.sort(names)

	self.rows = {}
	local h = 29

	for _, name in ipairs(names) do
		local method = documented[name]

		if type(method) == "string" then
			method = { description = method }
		end

		local signature = name
		for _, arg in ipairs(method.arguments or {}) do
			signature = signature .. " <" .. (arg.name or "value") .. ":" .. (arg.type or "any") .. ">"
		end

		local row = {
			signature = wrap(signature, self.width - 20, 12),
			description = wrap(method.description, self.width - 20, 11),
			inlet = method.inlet and ("Inlet " .. tostring(method.inlet)) or nil,
		}

		h = h + #row.signature * 15 + #row.description * 14
		h = h + (row.inlet and 12 or 0) + 9

		self.rows[#self.rows + 1] = row
	end

	if #self.rows == 0 then
		h = h + 18
	end

	self:set_size(self.width, h)
	return true
end

-- ─────────────────────────────────────
function methods:paint(g)
	local w, h = self:get_size()

	g:set_color(255, 255, 255)
	g:fill_rect(0, 0, w, h)

	g:set_color(101, 79, 240)
	g:draw_text("Methods", 10, 4, w - 20, 14)
	g:fill_rect(0, 23, w, 1)

	local y = 29

	if #self.rows == 0 then
		g:set_color(85, 85, 85)
		g:draw_text("No methods documented.", 10, y, w - 20, 11)
		return
	end

	for i, row in ipairs(self.rows) do
		g:set_color(101, 79, 240)
		for _, line in ipairs(row.signature) do
			g:draw_text(line, 10, y, w - 20, 12)
			y = y + 15
		end

		g:set_color(0, 0, 0)
		for _, line in ipairs(row.description) do
			g:draw_text(line, 10, y, w - 20, 11)
			y = y + 14
		end

		if row.inlet then
			g:set_color(85, 85, 85)
			g:draw_text(row.inlet, 10, y, w - 20, 9)
			y = y + 12
		end

		if i < #self.rows then
			g:set_color(220, 220, 220)
			g:fill_rect(10, y + 3, w - 20, 1)
		end

		y = y + 9
	end
end
