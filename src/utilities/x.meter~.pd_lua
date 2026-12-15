local mcmeter = pd.Class:new():register("x.meter~")
local theme = require("xlab_theme")

-- ─────────────────────────────────────
function mcmeter:initialize(_, args)
	self.inlets = { SIGNAL }
	self.outlets = 0
	self.inchans = 4
	self.meter_width = 6
	self.height = 120
	self.frames = 20
	self.neednewrms = true
	self.needdraw = true

	for i, arg in ipairs(args) do
		if arg == "-frame" then
			self.frames = type(args[i + 1]) == "number" and args[i + 1] or 5
		elseif arg == "-width" then
			self.meter_width = type(args[i + 1]) == "number" and args[i + 1] or 4
		elseif arg == "-inchs" then
			self.inchans = type(args[i + 1]) == "number" and args[i + 1] or 1
		elseif arg == "-height" then
			self.height = type(args[i + 1]) == "number" and args[i + 1] or 4
		end
	end

	self.width = self.meter_width * self.inchans
	self:set_size(self.width, self.height)
	return true
end

-- ─────────────────────────────────────
function mcmeter:update_args()
	local args = {
		"-width",
		self.meter_width,
	}
	table.insert(args, "-height")
	table.insert(args, self.height)
	table.insert(args, "-frames")
	table.insert(args, self.frames)
	table.insert(args, "-inchs")
	table.insert(args, self.inchans)
	self:set_args(args)
end

-- ─────────────────────────────────────
function mcmeter:postinitialize()
	self.clock = pd.Clock:new():register(self, "tick")
	self.clock:delay(0)
end

-- ─────────────────────────────────────
function mcmeter:tick()
	self:repaint(3)
	self.clock:delay(1 / self.frames * 1000)
	self.neednewrms = true
end

-- ─────────────────────────────────────
function mcmeter:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize("", {})
	self:repaint()
end

-- ─────────────────────────────────────
function mcmeter:in_1_frames(args)
	self.frames = args[1]
	if self.frames < 1 then
		self:error("[mc.meter~] invalid frames value")
		self.frames = 30
		return
	end
	self:update_args()
end

-- ─────────────────────────────────────
function mcmeter:in_1_width(args)
	self.meter_width = args[1]
	if self.meter_width < 1 then
		self:error("[mc.meter~] invalid width value")
		self.meter_width = 1
	end

	self.width = self.meter_width * self.inchans
	if self.width < 8 then
		self.width = 8
		self.meter_width = math.floor(8 / self.inchans + 0.5)
	end
	self:set_size(self.inchans * self.meter_width, self.height)
	self:repaint()
	self:update_args()
end

-- ─────────────────────────────────────
function mcmeter:in_1_height(args)
	self.height = args[1]
	self:set_size(self.inchans * self.meter_width, self.height)
	self:repaint()
	self:update_args()
end

-- ─────────────────────────────────────
function mcmeter:dsp(samplerate, blocksize, inchans)
	self.blocksize = blocksize
	self.inchans = inchans[1]
	self.samplerate = samplerate
	self.width = self.meter_width * self.inchans
	self:update_args()
	if self.width < 8 then
		self.width = 8
		self.meter_width = math.floor(8 / self.inchans + 0.5)
	end
	self.meters = {}
	for i = 1, self.inchans do
		self.meters[i] = { rms = 0, clipped_warning = false }
	end

	self:set_size(self.width, self.height)
	self:repaint()
end

-- ─────────────────────────────────────
function mcmeter:perform(in1)
	self.invectorsize = self.blocksize * self.inchans
	if not self.neednewrms then
		if #in1 ~= self.invectorsize then
			self.inchans = #in1 / self.blocksize
			self:set_size(self.inchans * self.meter_width, self.height)
		end
		return
	end
	for ch = 1, self.inchans do
		local sum = 0
		local start_idx = (ch - 1) * self.blocksize + 1
		local end_idx = ch * self.blocksize
		for i = start_idx, end_idx do
			sum = sum + in1[i] * in1[i]
		end
		self.meters[ch].rms = math.sqrt(sum / self.blocksize)
	end
	self.neednewrms = false
	self.needdraw = true
end

--╭─────────────────────────────────────╮
--│                PAINT                │
--╰─────────────────────────────────────╯
-- ─────────────────────────────────────
function mcmeter:update_geometry()
	local w, h = self:get_size()

	self.width = math.floor(w)
	self.height = math.floor(h)
	self.meter_width = self.width / math.max(1, self.inchans)
end

-- ─────────────────────────────────────
function mcmeter:channel_bounds(ch)
	local x1 = math.floor((ch - 1) * self.meter_width + 0.5)
	local x2 = math.floor(ch * self.meter_width + 0.5)

	local gap = self.meter_width >= 3 and 1 or 0

	x1 = math.max(1, x1 + gap)
	x2 = math.min(self.width - 1, x2)

	return x1, math.max(0, x2 - x1)
end

-- ─────────────────────────────────────
function mcmeter:paint(g)
	self:update_geometry()

	g:set_color(table.unpack(pd.bg_color()))
	g:fill_all()

	g:set_color(table.unpack(pd.fg_color()))
	g:stroke_rect(0, 0, self.width, self.height, 1)
end

-- ─────────────────────────────────────
function mcmeter:paint_layer_2(g)
	self:update_geometry()

	-- Hide separators when channels are too narrow.
	if self.meter_width < 3 then
		return
	end

	g:set_color(table.unpack(pd.fg_color()))

	for ch = 1, self.inchans - 1 do
		local x = math.floor(ch * self.meter_width + 0.5)

		g:fill_rect(x, 1, 1, self.height - 2)
	end
end

-- ─────────────────────────────────────
function mcmeter:paint_layer_3(g)
	self:update_geometry()

	if not self.meters then
		return
	end

	local selection = pd.sel_color()
	local peak_color = pd.gop_color()

	local available_height = math.max(0, self.height - 2)

	for ch = 1, self.inchans do
		local meter = self.meters[ch]
		local rms = meter and meter.rms or 0

		rms = math.min(math.max(rms, 0), 1)

		local x, w = self:channel_bounds(ch)

		local h = math.floor(available_height * rms + 0.5)
		h = math.min(available_height, math.max(2, h))

		local y = self.height - h - 1

		if w > 0 and h > 0 then
			g:set_color(theme.mix(selection, peak_color, rms))
			g:fill_rect(x, y, w, h)
		end
	end
end
