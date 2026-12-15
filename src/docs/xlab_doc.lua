local doc = {}
local theme = require("xlab_theme")
local width = 500
local fontsize = 10
local line_height = 13
local row_gap = 9
local section_gap = 14
local json_ok, json = pcall(require, "dkjson")
local objects_cache = nil

local directory = debug.getinfo(1, "S").source:match("^@(.+[/\\])") or "./"

-- ─────────────────────────────────────
-- ─────────────────────────────────────
function doc.load_all(self)
	if objects_cache then
		return objects_cache
	end

	if not json_ok then
		self:error("[xlab docs] dkjson.lua is required")
		return nil
	end

	local file = io.open(directory .. "objects.json", "r")
	if not file then
		self:error("[xlab docs] Could not open objects.json")
		return nil
	end

	local content = file:read("*a")
	file:close()

	local objects, _, err = json.decode(content)

	if err or type(objects) ~= "table" then
		self:error("[xlab docs] Invalid JSON: " .. tostring(err))
		return nil
	end

	objects_cache = objects

	return objects_cache
end

-- ─────────────────────────────────────
function doc.load(self, object, allow_unknown)
	if type(object) ~= "string" then
		self:error("[xlab docs] Object name required")
		return nil
	end

	local objects = doc.load_all(self)

	if not objects then
		return nil
	end

	if type(objects[object]) ~= "table" then
		if not allow_unknown then
			self:error("[xlab docs] Unknown object: " .. object)
		end
		return nil
	end

	return objects[object]
end

-- ─────────────────────────────────────
function doc.reload(self)
	objects_cache = nil
	return doc.load_all(self)
end

-- ─────────────────────────────────────
local function length(text)
	return utf8.len(text) or #text
end

-- ─────────────────────────────────────
local function wrap(text, width, font_size)
	local limit = math.max(1, math.floor(width / (font_size * 0.68)))
	local lines = {}
	text = tostring(text or "")

	if text == "" then
		return lines
	end

	for paragraph in (text .. "\n"):gmatch("(.-)\n") do
		local line = ""

		for token in paragraph:gmatch("%S+") do
			local word = token

			while length(word) > limit do
				if line ~= "" then
					lines[#lines + 1] = line
					line = ""
				end

				local cut = utf8.offset(word, limit + 1) or (#word + 1)
				lines[#lines + 1] = word:sub(1, cut - 1)
				word = word:sub(cut)
			end

			if word ~= "" then
				if line ~= "" and length(line) + length(word) + 1 > limit then
					lines[#lines + 1] = line
					line = word
				else
					line = line == "" and word or line .. " " .. word
				end
			end
		end

		if line ~= "" then
			lines[#lines + 1] = line
		end
	end

	return lines
end

-- ─────────────────────────────────────
function doc.value_details(value)
	local range = value.range

	if value.values and #value.values > 0 then
		local choices = {}
		for i, choice in ipairs(value.values) do
			choices[i] = tostring(choice)
		end
		range = table.concat(choices, ", ")
	elseif not range then
		if value.min ~= nil and value.max ~= nil then
			range = value.min .. " to " .. value.max
		elseif value.min ~= nil then
			range = "at least " .. value.min
		elseif value.max ~= nil then
			range = "up to " .. value.max
		end
	end

	if value.unit then
		if range and value.range then
			return range .. " (" .. value.unit .. ")"
		end
		return range and range .. " " .. value.unit or value.unit
	end
	return range
end

-- ─────────────────────────────────────
function doc.port(kind, value, index)
	if type(value) == "string" then
		return kind .. " " .. index, value
	end

	local title = kind .. " " .. index
	if value.type then
		title = title .. " : " .. tostring(value.type)
	end

	return title, value.description or "", false, { detail = doc.value_details(value) }
end

-- ─────────────────────────────────────
function doc.technical(value)
	if type(value) == "string" then
		return "", value, true
	end

	return value.title or "", value.description or "", true
end

-- ─────────────────────────────────────
function doc.reference(value)
	if type(value) == "string" then
		return "", value, false
	end

	local authors = value.authors or value.author or ""
	if type(authors) == "table" then
		authors = table.concat(authors, ", ")
	end

	local title = tostring(authors)

	if value.year then
		title = title == "" and tostring(value.year) or title .. " (" .. tostring(value.year) .. ")"
	end

	local lines = {}
	for _, field in ipairs({ "title", "description", "doi", "url" }) do
		if value[field] then
			local text = tostring(value[field])
			if field == "doi" then
				text = "DOI: " .. text
			end
			lines[#lines + 1] = text
		end
	end

	return title, table.concat(lines, "\n"), false
end

-- ─────────────────────────────────────
function doc.initialize(self, args, title, field, formatter)
	self.inlets = 0
	self.outlets = 0

	args = args or {}
	local data = doc.load(self, args[1])

	if not data then
		return false
	end

	self.title = title
	self.width = width
	self.rows = {}

	local items = (type(field) == "function" and field(data) or data[field]) or {}
	if type(items) ~= "table" then
		self:error("[xlab docs] Invalid documentation for " .. title)
		return false
	end

	local h = 25

	for index, value in ipairs(items) do
		if type(value) ~= "string" and type(value) ~= "table" then
			self:error("[xlab docs] Invalid entry in " .. title)
			return false
		end

		local heading, description, bullet, options = formatter(value, index)
		options = type(options) == "table" and options or {}
		local x = bullet and 21 or 10
		local section = options.section == true
		local body_x = x + (options.indent or 0)
		if section then
			x = 10
			body_x = x
		end

		local row = {
			heading = wrap(heading, self.width - x - 10, fontsize),
			detail = wrap(options.detail, self.width - body_x - 10, fontsize),
			description = wrap(description, self.width - body_x - 10, fontsize),
			bullet = bullet,
			section = section,
			x = x,
			body_x = body_x,
		}

		local lines = #row.heading + #row.detail + #row.description
		if lines > 0 then
			row.top_gap = section and #self.rows > 0 and section_gap or 0
			row.height = lines * line_height + row_gap
			h = h + row.height + row.top_gap
			self.rows[#self.rows + 1] = row
		end
	end

	if #self.rows == 0 then
		h = h + 18
	end

	self:set_size(self.width, h)
	return true
end

-- ─────────────────────────────────────
function doc.paint(self, g)
	local w, h = self:get_size()
	local background = pd.bg_color()
	local foreground = pd.fg_color()
	local selection = pd.sel_color()
	local muted = { theme.mix(background, foreground, 0.75) }
	local section_rule = { theme.mix(background, selection, 0.5) }
	local row_rule = { theme.mix(background, foreground, 0.15) }

	g:set_color(table.unpack(background))
	g:fill_rect(0, 0, w, h)

	g:set_color(table.unpack(selection))
	g:draw_text(self.title, 10, 4, w - 20, fontsize)
	g:fill_rect(0, 19, w, 1)

	local y = 25

	if #self.rows == 0 then
		g:set_color(table.unpack(muted))
		g:draw_text("No entries documented.", 10, y, w - 20, fontsize)
		return
	end

	for i, row in ipairs(self.rows) do
		if row.section then
			y = y + row.top_gap

			-- The main title already separates the first section.
			if i > 1 then
				g:set_color(table.unpack(section_rule))
				g:fill_rect(10, y, w - 20, 1)
			end

			g:set_color(table.unpack(selection))
			local text_y = y + 5
			for _, line in ipairs(row.heading) do
				g:draw_text(line, row.x, text_y, w - row.x - 10, fontsize)
				text_y = text_y + line_height
			end
			y = y + row.height
		else
			g:set_color(table.unpack(selection))

			if row.bullet then
				g:fill_rect(10, y + 4, 4, 4)
			end

			for _, line in ipairs(row.heading) do
				g:draw_text(line, row.x, y, w - row.x - 10, fontsize)
				y = y + line_height
			end

			g:set_color(table.unpack(muted))
			for _, line in ipairs(row.detail) do
				g:draw_text(line, row.body_x, y, w - row.body_x - 10, fontsize)
				y = y + line_height
			end

			g:set_color(table.unpack(foreground))
			for _, line in ipairs(row.description) do
				g:draw_text(line, row.body_x, y, w - row.body_x - 10, fontsize)
				y = y + line_height
			end

			local next_row = self.rows[i + 1]
			if next_row and not next_row.section then
				g:set_color(table.unpack(row_rule))
				g:fill_rect(10, y + 3, w - 20, 1)
			end

			y = y + row_gap
		end
	end
end

return doc
