local row = pd.Class:new():register("x.docs.object")

local ROW_WIDTH, ROW_HEIGHT = 650, 40
local BOX_TOP, BOX_HEIGHT = 3, 18
local PORT_WIDTH, PORT_HEIGHT = 7, 3
local BANG_SIZE, BANG_GAP = 18, 6
local HELP_LABEL = "Help Patch"
local HELP_LABEL_WIDTH = 72
local DESCRIPTION_X = 264

-- ─────────────────────────────────────
local function draw_ports(g, count, box_width, y)
	for port = 0, count - 1 do
		local x = 1 + math.floor(port * (box_width - PORT_WIDTH) / math.max(1, count - 1))
		g:fill_rect(x, y, PORT_WIDTH, PORT_HEIGHT)
	end
end

-- ─────────────────────────────────────
function row:initialize(_, args)
	local name = args[1]
	if type(name) ~= "string" or name:find("[/\\]") then
		self:error("[x.docs.object] An object name is required")
		return false
	end

	self.name = name
	if type(args[2]) == "number" and type(args[3]) == "number" then
		self.input_count = math.max(0, math.floor(args[2]))
		self.output_count = math.max(0, math.floor(args[3]))
		self.source_dir = args[4]
		self.description = table.concat(args, " ", 5)
	else
		local data = require("xlab_doc").load(self, name, true) or {}
		self.input_count = #(data.inlets or {})
		self.output_count = #(data.outlets or {})
		self.description = data.description or ""
	end

	-- Pd's 10-point object boxes use six pixels per character and two-pixel side margins.
	self.box_width = math.max(3, utf8.len(name) or #name) * 6 + 4
	self.bang_x = 1 + self.box_width + BANG_GAP
	self.help_label_x = self.bang_x + BANG_SIZE + BANG_GAP
	self.description_x = math.max(DESCRIPTION_X, self.help_label_x + HELP_LABEL_WIDTH + 4)
	self.clock = pd.Clock:new():register(self, "reset_bang")
	self:set_size(math.max(ROW_WIDTH, self.description_x + 300), ROW_HEIGHT)
	return true
end

-- ─────────────────────────────────────
function row:paint(g)
	local width = self:get_size()
	local box_width, bang_x = self.box_width, self.bang_x

	g:set_color(255, 255, 255)
	g:fill_rect(1, BOX_TOP, box_width, BOX_HEIGHT)
	g:fill_rect(bang_x, BOX_TOP, BANG_SIZE, BANG_SIZE)
	g:set_color(0, 0, 0)
	g:stroke_rect(1, BOX_TOP, box_width, BOX_HEIGHT, 1)
	draw_ports(g, self.input_count, box_width, BOX_TOP)
	draw_ports(g, self.output_count, box_width, BOX_TOP + BOX_HEIGHT - PORT_HEIGHT + 1)
	g:draw_text(self.name, 3, BOX_TOP + 3, box_width, 10)

	g:stroke_rect(bang_x, BOX_TOP, BANG_SIZE, BANG_SIZE, 1)
	if self.banged then
		g:fill_ellipse(bang_x + 2, BOX_TOP + 2, 14, 14)
	else
		g:stroke_ellipse(bang_x + 2, BOX_TOP + 2, 14, 14, 1)
	end

	g:draw_text(HELP_LABEL, self.help_label_x, BOX_TOP + 3, HELP_LABEL_WIDTH, 10)
	g:draw_text(self.description, self.description_x, BOX_TOP + 3, width - self.description_x, 10)
end

-- ─────────────────────────────────────
function row:mouse_down(x, y)
	if x < self.bang_x or x > self.bang_x + BANG_SIZE or y < BOX_TOP or y > BOX_TOP + BANG_SIZE then
		return
	end

	self.banged = true
	self:repaint()
	self.clock:delay(120)

	local filename = self.name .. "-help.pd"
	local directories = { self._canvaspath, self._loadpath }
	if type(self.source_dir) == "string" then
		table.insert(directories, 1, self._canvaspath .. self.source_dir .. "/")
	end
	for _, directory in ipairs(directories) do
		local file = io.open(directory .. filename, "rb")
		if file then
			file:close()
			pd.send("pd", "open", { filename, directory })
			return
		end
	end
	self:error("[x.docs.object] Could not find " .. filename)
end

-- ─────────────────────────────────────
function row:reset_bang()
	self.banged = false
	self:repaint()
end

-- ─────────────────────────────────────
function row:finalize()
	self.clock:destruct()
end
