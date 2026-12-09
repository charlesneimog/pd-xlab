local cputime = pd.Class:new():register("x.cpuuse")
local theme = require("xlab_theme")

-- ─────────────────────────────────────
function cputime:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	self.interval = tonumber(args and args[1]) or 1000
	self.start = os.clock()
	self.max_cpu = 100

	self.cpu = 0
	self.history = {}
	self.history_size = 25

	self:set_size(40, 13)

	self.clock = pd.Clock:new():register(self, "tick")
	self.clock:delay(self.interval)

	return true
end

-- ─────────────────────────────────────
function cputime:tick()
	local now = os.clock()
	local elapsed = (now - self.start) * 1000
	local cpu = (elapsed / self.interval) * 100

	self.start = now
	self.clock:delay(self.interval)

	if cpu > 100 then
		self:error(string.format("[x.cputime] High CPU usage!"))
		return
	end

	self.cpu = cpu
	table.insert(self.history, cpu)
	if #self.history > self.history_size then
		table.remove(self.history, 1)
	end
	self:repaint()
end

-- ─────────────────────────────────────
function cputime:finalize()
	self.clock:destruct()
end

-- ─────────────────────────────────────
function cputime:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize()
end

-- ─────────────────────────────────────
function cputime:set_cpu_color(g, cpu, colors)
	local band = math.max(1, math.min(4, math.floor(cpu / 25) + 1))
	g:set_color(table.unpack(colors[band]))
end

-- ─────────────────────────────────────
function cputime:paint(g)
	local w, h = self:get_size()

	local left = 2
	local right = w - 2
	local top = 10
	local bottom = h - 2

	g:set_color(table.unpack(pd.bg_color()))
	g:fill_all()

	local foreground = pd.fg_color()
	local selection = pd.sel_color()
	local colors = { foreground, { theme.mix(foreground, selection, 0.5) }, selection, pd.gop_color() }

	local font_size = 8
	self:set_cpu_color(g, self.cpu, colors)
	g:draw_text(
		string.format("CPU %02d%%", math.min(99, math.floor(self.cpu))),
		2,
		(h - font_size) / 2,
		w - 4,
		font_size
	)

	local count = #self.history
	local step = (right - left) / (self.history_size - 1)
	local graph_h = bottom - top

	for i = 2, count do
		local x1 = right - (count - i + 1) * step
		local x2 = right - (count - i) * step

		local y1 = bottom - self.history[i - 1] / 100 * graph_h
		local y2 = bottom - self.history[i] / 100 * graph_h

		self:set_cpu_color(g, self.history[i], colors)

		local path = Path(x1, y1)
		path:line_to(x2, y2)
		g:stroke_path(path, 1)
	end
end
