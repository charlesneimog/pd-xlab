local row = pd.Class:new():register("x.docs.object")

-- ─────────────────────────────────────
function row:initialize(_, args)
	args = args or {}
	self.inlets = 0
	self.outlets = 0
	self.name = args[1]
	self.banged = false

	if type(self.name) ~= "string" or self.name == "" or self.name:find("[/\\]") then
		self:error("An object name is required")
		return false
	end

	if type(args[2]) == "number" and type(args[3]) == "number" then
		self.input_count = math.max(0, math.floor(args[2]))
		self.output_count = math.max(0, math.floor(args[3]))
		self.source_dir = args[4]
		self.description = table.concat(args, " ", 5)
	else
		local data = require("xlab_doc").load(self, self.name, true) or {}

		self.input_count = #(data.inlets or {})
		self.output_count = #(data.outlets or {})
		self.description = data.description or ""
	end

	-- Pd Vanilla: standard 10-point font metrics.
	self.font_size = 10
	self.box_height = 13 + 3 + 2
	self.box_width = math.max(3, utf8.len(self.name) or #self.name) * 6 + 4
	self.bang_size = self.box_height

	self.bang_x = self.box_width + 7
	self.help_x = self.bang_x + self.bang_size + 6
	self.description_x = math.max(264, self.help_x + 76)

	local desc_width = (utf8.len(self.description) or #self.description) * 6 + 4

	self:set_size(math.max(650, self.description_x + math.max(300, desc_width)), 40)

	self.clock = pd.Clock:new():register(self, "reset_bang")

	return true
end

-- ─────────────────────────────────────
function row:draw_ports(g, count, x, y, width)
	-- Pd: IOWIDTH = 7, IHEIGHT = OHEIGHT = 3.
	for i = 0, count - 1 do
		local onset = x + math.floor((width - 7) * i / math.max(1, count - 1))

		-- Native Tk rectangle: fill and one-pixel outline.
		g:fill_rect(onset, y, 7, 2)
		g:stroke_rect(onset, y, 7, 2, 1)
	end
end

-- ─────────────────────────────────────
function row:draw_object(g)
	local x, y = 1, 3
	local w, h = self.box_width, self.box_height

	g:set_color(table.unpack(pd.fg_color()))

	-- Native Pd draws object borders using a closed path.
	local border = Path(x, y)
	border:line_to(x + w, y)
	border:line_to(x + w, y + h)
	border:line_to(x, y + h)
	border:close()

	g:stroke_path(border, 1)

	self:draw_ports(g, self.input_count, x, y, w)
	self:draw_ports(g, self.output_count, x, y + h - 2, w)

	-- Width 0 disables Tk's automatic text wrapping.
	g:draw_text(self.name, x + 2, y + 3, 0, self.font_size)
end

-- ─────────────────────────────────────
function row:draw_bang(g)
	local x, y, s = self.bang_x, 3, self.bang_size
	local foreground = pd.fg_color()

	g:set_color(table.unpack(pd.bg_color()))
	g:fill_rect(x, y, s, s)

	g:set_color(table.unpack(foreground))
	g:stroke_rect(x, y, s, s, 1)

	if self.banged then
		g:set_color(table.unpack(pd.sel_color()))
		g:fill_ellipse(x + 1, y + 1, s - 2, s - 2)
		g:set_color(table.unpack(foreground))
	end

	g:stroke_ellipse(x + 1, y + 1, s - 2, s - 2, 1)

	-- Default native bang inlet and outlet.
	self:draw_ports(g, 1, x, y, s)
	self:draw_ports(g, 1, x, y + s - 2, s)

	g:draw_text("Help Patch", self.help_x, y + 3, 0, self.font_size)
end

-- ─────────────────────────────────────
function row:open_help()
	local filename = self.name .. "-help.pd"
	local directories = {
		self._canvaspath or "",
		self._loadpath or "",
	}

	if type(self.source_dir) == "string" and self._canvaspath then
		local base = self._canvaspath:gsub("[/\\]+$", "")
		table.insert(directories, 1, base .. "/" .. self.source_dir)
	end

	for _, directory in ipairs(directories) do
		if directory ~= "" then
			local dir = directory:gsub("[/\\]+$", "") .. "/"
			local file = io.open(dir .. filename, "rb")

			if file then
				file:close()
				pd.send("pd", "open", { filename, dir })
				return
			end
		end
	end

	self:error("Could not find " .. filename)
end

-- ─────────────────────────────────────
function row:mouse_down(x, y)
	if x < self.bang_x or x > self.bang_x + self.bang_size or y < 3 or y > 3 + self.bang_size then
		return
	end

	self.banged = true
	self:repaint()
	self.clock:delay(250)

	self:open_help()
end

-- ─────────────────────────────────────
function row:reset_bang()
	self.banged = false
	self:repaint()
end

-- ─────────────────────────────────────
function row:finalize()
	if self.clock then
		self.clock:destruct()
	end
end

-- ─────────────────────────────────────
function row:paint(g)
	self:draw_object(g)
	self:draw_bang(g)

	g:set_color(table.unpack(pd.fg_color()))
	g:draw_text(self.description, self.description_x, 6, 0, self.font_size)
end
