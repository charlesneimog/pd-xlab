local editor = pd.Class:new():register("x.dddd.editor")
local dddd = require("dddd")
local json = require("dkjson")

local keys = {
	Space = " ",
	bracketleft = "[",
	bracketright = "]",
	parenleft = "(",
	parenright = ")",
	minus = "-",
	plus = "+",
	period = ".",
	comma = ",",
	underscore = "_",
	slash = "/",
	asterisk = "*",
	equal = "=",
	colon = ":",
	semicolon = ";",
	braceleft = "{",
	braceright = "}",
	apostrophe = "'",
	quotedbl = '"',
}

-- ─────────────────────────────────────
function editor:initialize(_, args)
	self.inlets = 1
	self.outlets = 1
	self:set_size(200, 100)

	self.text = {}
	self.cursor = 0
	self.first = 1
	self.ctrl = false
	self.cell = 7
	self.line = 14
	self.padding = 6
	self.focused = false

	self:set_text("()")
	self.cursor = 1
	self.receiver = pd.Receive:new():register(self, "#keyname", "keyboard")
	return true
end

-- ─────────────────────────────────────
function editor:finalize()
	if self.receiver then
		self.receiver:destruct()
	end
end

-- ─────────────────────────────────────
function editor:set_text(text)
	self.text = {}
	for _, code in utf8.codes(text) do
		self.text[#self.text + 1] = utf8.char(code)
	end
	self.cursor = #self.text
	self.first = 1
end

-- ─────────────────────────────────────
function editor:layout()
	local w, h = self:get_size()
	local columns = math.max(1, math.floor((w - 2 * self.padding - 1) / self.cell))
	local visible = math.max(1, math.floor((h - 2 * self.padding) / self.line))
	local rows = { { start = 0, chars = {} } }
	local row = rows[1]

	for i, c in ipairs(self.text) do
		if c == "\n" then
			row = { start = i, chars = {} }
			rows[#rows + 1] = row
		else
			if #row.chars >= columns then
				row = { start = i - 1, chars = {} }
				rows[#rows + 1] = row
			end
			row.chars[#row.chars + 1] = c
		end
	end

	local r = 1
	for i = 2, #rows do
		if rows[i].start > self.cursor then
			break
		end
		r = i
	end
	local col = self.cursor - rows[r].start

	-- Keep cursor visible.
	self.first = math.max(1, math.min(self.first, math.max(1, #rows - visible + 1)))
	if r < self.first then
		self.first = r
	elseif r >= self.first + visible then
		self.first = r - visible + 1
	end
	return rows, r, col, visible
end

-- ─────────────────────────────────────
function editor:insert(text)
	for _, code in utf8.codes(text) do
		table.insert(self.text, self.cursor + 1, utf8.char(code))
		self.cursor = self.cursor + 1
	end
end

-- ─────────────────────────────────────
function editor:keyboard(sel, atoms)
	if #atoms < 2 then
		return
	end
	local state, key = atoms[1], tostring(atoms[2])

	if key == "Control_L" or key == "Control_R" then
		self.ctrl = state == 1
		return
	end

	if not self.focused or state ~= 1 then
		return
	end

	if key == "Escape" then
		self.focused = false
	elseif self.ctrl then
		if key == "Return" then
			self:in_1_bang()
		end
		return
	elseif key == "Left" then
		self.cursor = math.max(0, self.cursor - 1)
	elseif key == "Right" then
		self.cursor = math.min(#self.text, self.cursor + 1)
	elseif key == "Up" or key == "Down" then
		local rows, r, col = self:layout()
		local target = rows[r + (key == "Up" and -1 or 1)]
		if target then
			self.cursor = target.start + math.min(col, #target.chars)
		end
	elseif key == "Home" or key == "End" then
		local rows, r = self:layout()
		self.cursor = rows[r].start
		if key == "End" then
			self.cursor = self.cursor + #rows[r].chars
		end
	elseif key == "BackSpace" then
		if self.cursor > 0 then
			table.remove(self.text, self.cursor)
			self.cursor = self.cursor - 1
		end
	elseif key == "Delete" then
		if self.cursor < #self.text then
			table.remove(self.text, self.cursor + 1)
		end
	elseif key == "Return" or key == "KP_Enter" then
		self:insert("\n")
	elseif key == "Tab" then
		self:insert("    ")
	elseif keys[key] then
		self:insert(keys[key])
	elseif utf8.len(key) == 1 then
		self:insert(key)
	end

	self:repaint()
end

-- ─────────────────────────────────────
function editor:in_1_dddd(atoms)
	local data = dddd:new_from_atoms(self, atoms)
	local t = data:get_table()
	self:set_text(json.encode(t, { indent = true }))
	self.cursor = 0
	self:repaint()
end

-- ─────────────────────────────────────
function editor:in_1_reset()
	self:set_text("[]")
	self.cursor = 1
	self:repaint()
end

-- ─────────────────────────────────────
function editor:in_1_format()
	local text = table.concat(self.text)
	text = text:gsub("%s+", " "):match("^%s*(.-)%s*$")

	local data = dddd:new_from_table(self, {})

	local ok, result = pcall(function()
		return data:lisplist_to_table(text)
	end)

	if not ok or type(result) ~= "table" then
		self:error("Invalid nested-list syntax.")
		return
	end

	if not self:validate() then
		self:error("[dddd.editor] Invalid dddd.")
		return
	end

	self:set_text(self:format_table(result))
	self.cursor = 0
	self:repaint()
end

-- ─────────────────────────────────────
function editor:in_1_symbol(text)
	self:set_text(text)
	self:repaint()
end

-- ─────────────────────────────────────
function editor:in_1_bang()
	local text = table.concat(self.text):gsub("%s+", " "):match("^%s*(.-)%s*$")
	local data = dddd:new_from_table(self, {})
	local ok, result = pcall(function()
		return data:lisplist_to_table(text)
	end)
	if not ok or type(result) ~= "table" then
		self:error("[dddd.editor] Invalid nested-list syntax.")
		return
	end

	if not self:validate() then
		self:error("[dddd.editor] Invalid dddd.")
		return
	end

	dddd:new_from_table(self, result):output(1)
end

-- ─────────────────────────────────────
function editor:in_1_reload()
	self:dofilex(self._scriptname)
	self:repaint()
end

-- ─────────────────────────────────────
function editor:format_table(t, depth)
	depth = depth or 0

	local indent = string.rep("    ", depth)
	local nested = false

	for _, v in ipairs(t) do
		if type(v) == "table" then
			nested = true
			break
		end
	end

	-- Keep simple lists on a single line.
	if not nested then
		local values = {}
		for _, v in ipairs(t) do
			values[#values + 1] = tostring(v)
		end
		return "[" .. table.concat(values, " ") .. "]"
	end

	-- Format nested lists recursively.
	local lines = { "[" }
	for _, v in ipairs(t) do
		local value

		if type(v) == "table" then
			value = self:format_table(v, depth + 1)
		else
			value = tostring(v)
		end

		lines[#lines + 1] = indent .. "    " .. value
	end

	lines[#lines + 1] = indent .. "]"
	return table.concat(lines, "\n")
end

-- ─────────────────────────────────────
function editor:validate()
	local text = table.concat(self.text)
	text = text:gsub("%s+", " "):match("^%s*(.-)%s*$")

	local open = text:sub(1, 1)
	local close

	if open == "[" then
		close = "]"
	elseif open == "(" then
		close = ")"
	else
		return false
	end

	local depth = 0

	for i = 1, #text do
		local c = text:sub(i, i)

		if c == open then
			depth = depth + 1
		elseif c == close then
			depth = depth - 1

			if depth < 0 then
				return false
			end

			if depth == 0 and i < #text then
				return false
			end
		elseif c == "[" or c == "]" or c == "(" or c == ")" then
			return false
		end
	end

	return depth == 0
end

-- ─────────────────────────────────────
function editor:mouse_down(x, y)
	self.focused = true

	local rows = self:layout()
	local r = math.max(1, math.min(#rows, self.first + math.floor((y - self.padding) / self.line)))
	local col = math.max(0, math.floor((x - self.padding) / self.cell + 0.5))

	self.cursor = rows[r].start + math.min(col, #rows[r].chars)
	self:repaint()
end

-- ─────────────────────────────────────
function editor:mouse_exit(x, y)
	self.focused = false
	self.ctrl = false
	self:repaint()
end

-- ─────────────────────────────────────
function editor:paint(g)
	local w, h = self:get_size()
	local rows, r, col, visible = self:layout()
	local foreground = pd.fg_color()
	local selection = pd.sel_color()

	g:set_color(table.unpack(pd.bg_color()))
	g:fill_all()

	g:set_color(table.unpack(foreground))

	for i = self.first, math.min(#rows, self.first + visible - 1) do
		local y = self.padding + (i - self.first) * self.line
		for j, c in ipairs(rows[i].chars) do
			local x = self.padding + (j - 1) * self.cell

			if c == "[" then
				g:draw_line(x + 2, y + 2, x + 5, y + 2)
				g:draw_line(x + 2, y + 2, x + 2, y + 11)
				g:draw_line(x + 2, y + 11, x + 5, y + 11)
			elseif c == "]" then
				g:draw_line(x + 1, y + 2, x + 4, y + 2)
				g:draw_line(x + 4, y + 2, x + 4, y + 11)
				g:draw_line(x + 1, y + 11, x + 4, y + 11)
			elseif c ~= " " then
				g:draw_text(c, x, y, 40, 10)
			end
		end
	end

	if self.focused then
		local x = self.padding + col * self.cell
		local y = self.padding + (r - self.first) * self.line
		g:set_color(table.unpack(selection))
		g:draw_line(x, y, x, y + self.line - 2)
	end
	g:stroke_rect(0, 0, w, h, 1)

	g:set_color(table.unpack(self:validate() and selection or pd.gop_color()))
	g:fill_rect(w - 5, 2, 3, 3)
end
