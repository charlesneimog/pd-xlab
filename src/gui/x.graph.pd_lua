local graph = pd.Class:new():register("x.graph")
local theme = require("xlab_theme")

-- ─────────────────────────────────────
function graph:initialize(_, args)
	args = args or {}
	self.inlets = 1
	self.outlets = 1

	self.xmin, self.xmax = 0, 1
	self.ymin, self.ymax = 0, 1

	self.points = {}
	self.selected = nil
	self.padding = 8

	local w = type(args[1]) == "number" and math.max(32, args[1]) or 200
	local h = type(args[2]) == "number" and math.max(32, args[2]) or 100

	self:set_size(w, h)
	return true
end

-- ─────────────────────────────────────
function graph:clamp(x, lo, hi)
	return math.max(lo, math.min(hi, x))
end

-- ─────────────────────────────────────
function graph:area()
	local w, h = self:get_size()
	local p = self.padding
	return p, p, w - 2 * p, h - 2 * p
end

-- ─────────────────────────────────────
function graph:to_point(x, y)
	local px, py, w, h = self:area()
	return self:clamp((x - px) / w, 0, 1),
		self:clamp(1 - (y - py) / h, 0, 1)
end

-- ─────────────────────────────────────
function graph:to_pixel(p)
	local px, py, w, h = self:area()
	return px + p.x * w, py + (1 - p.y) * h
end

-- ─────────────────────────────────────
function graph:in_1(sel, atoms)
	if sel ~= "x-range" and sel ~= "y-range" then
		self:error("[x.graph] Unknown message: " .. sel)
		return
	end

	local lo, hi = atoms[1], atoms[2]
	if type(lo) ~= "number" or type(hi) ~= "number"
		or not (lo < hi) or lo == -math.huge or hi == math.huge then
		self:error("[x.graph] Expected a valid minimum and maximum.")
		return
	end

	if sel == "x-range" then
		self.xmin, self.xmax = lo, hi
	else
		self.ymin, self.ymax = lo, hi
	end
	self:repaint()
end

-- ─────────────────────────────────────
function graph:in_1_bang()
	local atoms = {}

	for _, p in ipairs(self.points) do
		atoms[#atoms + 1] = self.xmin + p.x * (self.xmax - self.xmin)
		atoms[#atoms + 1] = self.ymin + p.y * (self.ymax - self.ymin)
	end

	self:outlet(1, "list", atoms)
end

-- ─────────────────────────────────────
function graph:in_1_clear()
	self.points = {}
	self.selected = nil
	self:repaint()
	self:in_1_bang()
end

-- ─────────────────────────────────────
function graph:in_1_reload()
	self:dofilex(self._scriptname)
	self:repaint()
end

-- ─────────────────────────────────────
function graph:mouse_down(x, y)
	local px, py, w, h = self:area()
	if x < px or x > px + w or y < py or y > py + h then
		return
	end

	local nx, ny = self:to_point(x, y)

	-- Select the closest existing point, if any.
	local best, best_dist = nil, 36
	for i, p in ipairs(self.points) do
		local sx, sy = self:to_pixel(p)
		local d = (x - sx)^2 + (y - sy)^2

		if d <= best_dist then
			best, best_dist = i, d
		end
	end

	if best then
		self.selected = best
	else
		-- A single Y value per X coordinate.
		for i, p in ipairs(self.points) do
			if math.abs(p.x - nx) * w < 0.5 then
				p.y = ny
				self.selected = i
				self:repaint()
				self:in_1_bang()
				return
			end
		end

		local point = { x = nx, y = ny }
		table.insert(self.points, point)

		table.sort(self.points, function(a, b)
			return a.x < b.x
		end)

		for i, p in ipairs(self.points) do
			if p == point then
				self.selected = i
				break
			end
		end
	end

	self:repaint()
	self:in_1_bang()
end

-- ─────────────────────────────────────
function graph:mouse_drag(x, y)
	local i = self.selected
	if not i then return end

	local nx, ny = self:to_point(x, y)
	local p = self.points[i]

	-- Keep the points ordered and prevent duplicate X values.
	local lo, hi = 0, 1
	local _, _, w = self:area()
	local gap = 0.5 / w

	if i > 1 then lo = self.points[i - 1].x + gap end
	if i < #self.points then hi = self.points[i + 1].x - gap end

	if lo <= hi then
		p.x = self:clamp(nx, lo, hi)
	end
	p.y = ny

	self:repaint()
	self:in_1_bang()
end

-- ─────────────────────────────────────
function graph:mouse_up(x, y)
	self.selected = nil
	self:repaint()
end

-- ─────────────────────────────────────
function graph:paint(g)
	local x, y, w, h = self:area()
	local background = pd.bg_color()
	local foreground = pd.fg_color()
	local selection = pd.sel_color()

	g:set_color(table.unpack(background))
	g:fill_all()

	g:set_color(theme.mix(background, foreground, 0.14))
	for i = 1, 3 do
		g:draw_line(x, y + i * h / 4, x + w, y + i * h / 4)
		g:draw_line(x + i * w / 4, y, x + i * w / 4, y + h)
	end

	g:set_color(theme.mix(background, foreground, 0.55))
	g:stroke_rect(x, y, w, h, 1)

	g:set_color(table.unpack(foreground))
	for i = 2, #self.points do
		local x1, y1 = self:to_pixel(self.points[i - 1])
		local x2, y2 = self:to_pixel(self.points[i])
		g:draw_line(x1, y1, x2, y2)
	end

	for i, p in ipairs(self.points) do
		local sx, sy = self:to_pixel(p)
		g:set_color(table.unpack(i == self.selected and selection or foreground))
		g:fill_ellipse(sx - 3, sy - 3, 6, 6)
	end
end
