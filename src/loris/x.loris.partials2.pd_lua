local loris = pd.Class:new():register("x.loris.partials")
local bhack = require("bhack")

local MAX_FREQUENCY = 20000
local AMP_LEVELS = 16
local AMP_RANGE_DB = 60

local function finite(value)
	return type(value) == "number" and value == value and math.abs(value) < math.huge
end

-- ─────────────────────────────────────
function loris:initialize(name, args)
	args = args or {}
	self.inlets = 1
	self.outlets = 1

	self.partials = {}
	self.current = nil

	self.max_time = 1
	self.max_frequency = MAX_FREQUENCY
	self.max_amplitude = 0
	self.show_points = false

	self.selected = {}
	self.selection_rect = nil
	self.zoom_region = nil
	self.view = nil
	self.zoom_history = {}
	self.zoom_mode = false

	self:set_size(args[1] or 600, args[2] or 300)

	return true
end

-- ─────────────────────────────────────
function loris:in_1_begin()
	self.selected = {}
	self.selection_rect = nil
	self.zoom_region = nil
	self.view = nil
	self.zoom_history = {}

	self.partials = {}
	self.current = nil

	self.max_time = 0
	self.max_frequency = MAX_FREQUENCY
	self.max_amplitude = 0
end

-- ─────────────────────────────────────
function loris:in_1_partial(atoms)
	local partial = {
		label = atoms[1],
		breakpoints = {},
	}

	self.partials[#self.partials + 1] = partial
	self.current = partial
end

-- ─────────────────────────────────────
function loris:in_1_points(atoms)
	if self.current == nil then
		self:error("No active partial")
		return
	end

	if #atoms % 5 ~= 0 then
		self:error("Invalid breakpoint data")
		return
	end

	local points = self.current.breakpoints

	for i = 1, #atoms, 5 do
		local bp = {
			time = atoms[i],
			frequency = atoms[i + 1],
			amplitude = atoms[i + 2],
			phase = atoms[i + 3],
			bandwidth = atoms[i + 4],
		}

		points[#points + 1] = bp
		self.max_time = math.max(self.max_time, bp.time)
		self.max_amplitude = math.max(self.max_amplitude, bp.amplitude)
	end
end

-- ─────────────────────────────────────
function loris:in_1_dddd(atoms)
	local dddd = bhack.dddd:new_from_id(self, atoms[1])

	if not dddd then
		self:error("[x.loris.partials] invalid dddd")
		return
	end

	local data = dddd:get_table()

	if type(data) ~= "table" then
		self:error("[x.loris.partials] expected a PartialList")
		return
	end

	-- Accept both a PartialList and { partials = PartialList }.
	data = data.partials or data

	if type(data) ~= "table" or (#data == 0 and next(data) ~= nil) then
		self:error("[x.loris.partials] expected a PartialList")
		return
	end

	-- Validate first; do not discard the current data on invalid input.
	local partials = {}
	local max_time, max_amplitude = 0, 0

	for i, partial in ipairs(data) do
		if type(partial) ~= "table" or type(partial.breakpoints) ~= "table" then
			self:error("[x.loris.partials] invalid partial " .. i)
			return
		end

		-- Copy the outer list so deleting a partial does not change the input.
		partials[i] = partial

		for j, bp in ipairs(partial.breakpoints) do
			if type(bp) ~= "table" or not finite(bp.time)
					or not finite(bp.frequency) or not finite(bp.amplitude) then
				self:error("[x.loris.partials] invalid breakpoint " .. i .. ":" .. j)
				return
			end

			max_time = math.max(max_time, bp.time)
			max_amplitude = math.max(max_amplitude, bp.amplitude)
		end
	end

	self:in_1_begin()
	self.partials = partials
	self.max_time = max_time
	self.max_amplitude = max_amplitude

	self:in_1_finish()
end

-- ─────────────────────────────────────
function loris:segment_distance(px, py, x1, y1, x2, y2)
	local dx = x2 - x1
	local dy = y2 - y1
	local length_squared = dx * dx + dy * dy
	if length_squared == 0 then
		return (px - x1) ^ 2 + (py - y1) ^ 2
	end
	local t = ((px - x1) * dx + (py - y1) * dy) / length_squared
	t = math.max(0, math.min(1, t))
	local x = x1 + t * dx
	local y = y1 + t * dy
	return (px - x) ^ 2 + (py - y) ^ 2
end

-- ─────────────────────────────────────
-- ─────────────────────────────────────
function loris:mouse_down(x, y)
	self.selected = {}
	self.zoom_region = nil

	self.selection_rect = {
		x1 = x,
		y1 = y,
		x2 = x,
		y2 = y,
	}

	self:repaint(2)
	self:repaint(3)
end

-- ─────────────────────────────────────
function loris:mouse_drag(x, y)
	if not self.selection_rect then
		return
	end

	self.selection_rect.x2 = x
	self.selection_rect.y2 = y

	self:repaint(3)
end

-- ─────────────────────────────────────
function loris:mouse_up(x, y)
	if not self.selection_rect then
		return
	end

	self.selection_rect.x2 = x
	self.selection_rect.y2 = y

	self:select_rect()

	self.selection_rect = nil

	if self.zoom_mode and self.zoom_region then
		self:in_1_zoom()
	else
		self:repaint(2)
		self:repaint(3)

		if not self.zoom_mode then
			self:output_selected()
		end
	end
end

-- ─────────────────────────────────────
function loris:output_selected()
	local partials = {}

	-- Preserve the order and complete breakpoint list of each partial.
	for i, partial in ipairs(self.partials) do
		if self.selected[i] then
			partials[#partials + 1] = partial
		end
	end

	local dddd = bhack.dddd:new_from_table(self, partials)

	if not dddd then
		self:error("[x.loris.partials] could not create selection dddd")
		return
	end

	dddd:output(1)
end

-- ─────────────────────────────────────
function loris:in_1_bang()
	self:output_selected()
end

-- ─────────────────────────────────────
function loris:view_bounds()
	if self.view then
		return self.view.t_min, self.view.t_max, self.view.f_min, self.view.f_max
	end

	return 0, math.max(self.max_time, 0.001), 0, MAX_FREQUENCY
end

-- ─────────────────────────────────────
function loris:rect_to_range(x1, y1, x2, y2)
	local w, h = self:get_size()
	local left, right, top, bottom = 28, w - 12, 6, h - 14

	if right <= left or bottom <= top then
		return nil
	end

	x1, x2 = math.max(left, x1), math.min(right, x2)
	y1, y2 = math.max(top, y1), math.min(bottom, y2)

	if x2 <= x1 or y2 <= y1 then
		return nil
	end

	local t_min, t_max, f_min, f_max = self:view_bounds()
	local sx = (t_max - t_min) / (right - left)
	local sy = (f_max - f_min) / (bottom - top)

	return {
		t_min = t_min + (x1 - left) * sx,
		t_max = t_min + (x2 - left) * sx,
		f_min = f_min + (bottom - y2) * sy,
		f_max = f_min + (bottom - y1) * sy,
	}
end

-- ─────────────────────────────────────
function loris:in_1_zoom()
	local region = self.zoom_region

	if not region or region.t_max <= region.t_min or region.f_max <= region.f_min then
		self:error("[x.loris.partials] drag a rectangle before zooming")
		return
	end

	local t_min, t_max, f_min, f_max = self:view_bounds()

	self.zoom_history[#self.zoom_history + 1] = {
		t_min = t_min,
		t_max = t_max,
		f_min = f_min,
		f_max = f_max,
	}

	self.view = region
	self.zoom_region = nil
	self.selection_rect = nil

	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_zoomout()
	self.view = table.remove(self.zoom_history)
	self.zoom_region = nil
	self.selection_rect = nil

	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_resetzoom()
	self.view = nil
	self.zoom_history = {}
	self.zoom_region = nil
	self.selection_rect = nil

	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_zoommode(atoms)
	self.zoom_mode = atoms[1] == 1
end

-- ─────────────────────────────────────
function loris:select_rect()
	local rect = self.selection_rect

	if not rect then
		return
	end

	local x1 = math.min(rect.x1, rect.x2)
	local x2 = math.max(rect.x1, rect.x2)
	local y1 = math.min(rect.y1, rect.y2)
	local y2 = math.max(rect.y1, rect.y2)

	self.zoom_region = nil

	if x2 - x1 >= 3 and y2 - y1 >= 3 then
		self.zoom_region = self:rect_to_range(x1, y1, x2, y2)
	end

	self.selected = {}

	if self.zoom_mode then
		return
	end

	if x2 - x1 < 3 and y2 - y1 < 3 then
		x1 = x1 - 5
		x2 = x2 + 5
		y1 = y1 - 5
		y2 = y2 + 5
	end

	local region = self:rect_to_range(x1, y1, x2, y2)

	if not region then
		return
	end

	local t_min, t_max = region.t_min, region.t_max
	local f_min, f_max = region.f_min, region.f_max

	for i = 1, #self.partials do
		local points = self.partials[i].breakpoints

		for j = 1, #points do
			local bp = points[j]

			if bp.time >= t_min and bp.time <= t_max and bp.frequency >= f_min and bp.frequency <= f_max then
				self.selected[i] = true
				break
			end
		end
	end
end

-- ─────────────────────────────────────
function loris:in_1_finish()
	self.current = nil
	self.max_time = math.max(self.max_time, 0.001)
	self:repaint()
	self:outlet(1, "bang", {})
end

-- ─────────────────────────────────────
function loris:in_1_clear()
	self:in_1_begin()
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_delete()
	local partials = self.partials
	local count = #partials
	local write = 1

	for read = 1, count do
		if not self.selected[read] then
			partials[write] = partials[read]
			write = write + 1
		end
	end

	for i = write, count do
		partials[i] = nil
	end

	self.selected = {}
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_dots(atoms)
	self.show_points = atoms[1] == 1
	self:repaint()
end

-- ─────────────────────────────────────
-- ─────────────────────────────────────
-- Convert linear amplitude to a quantized relative dB level.
function loris:amplitude_level(amplitude)
	if amplitude <= 0 or self.max_amplitude <= 0 then
		return 0
	end

	local db = 20 * math.log(amplitude / self.max_amplitude, 10)
	local normalized = math.max(0, math.min(1, 1 + db / AMP_RANGE_DB))

	return math.floor(normalized * (AMP_LEVELS - 1) + 0.5)
end

-- ─────────────────────────────────────
function loris:amplitude_style(g, level, selected)
	local a = level / (AMP_LEVELS - 1)

	-- Quiet: pale blue; loud: deep red.
	-- Use a wider stroke for stronger components.
	local r = math.floor(205 + (172 - 205) * a + 0.5)
	local green = math.floor(220 + (38 - 220) * a + 0.5)
	local b = math.floor(239 + (46 - 239) * a + 0.5)
	local thickness = 0.6 + 2.6 * a

	if selected then
		thickness = thickness + 2
	end

	g:set_color(r, green, b)

	return thickness
end

-- ─────────────────────────────────────
-- Return the visible portion of a segment as interpolation parameters.
local function clip_segment(t1, f1, t2, f2, t_min, t_max, f_min, f_max)
	if t1 >= t_min and t1 <= t_max and t2 >= t_min and t2 <= t_max
			and f1 >= f_min and f1 <= f_max and f2 >= f_min and f2 <= f_max then
		return 0, 1
	end

	if (t1 < t_min and t2 < t_min) or (t1 > t_max and t2 > t_max)
			or (f1 < f_min and f2 < f_min) or (f1 > f_max and f2 > f_max) then
		return nil
	end

	local u1, u2 = 0, 1
	local dt, df = t2 - t1, f2 - f1

	if dt == 0 then
		if t1 < t_min or t1 > t_max then
			return nil
		end
	else
		local a, b = (t_min - t1) / dt, (t_max - t1) / dt
		u1 = math.max(u1, math.min(a, b))
		u2 = math.min(u2, math.max(a, b))
	end

	if df == 0 then
		if f1 < f_min or f1 > f_max then
			return nil
		end
	else
		local a, b = (f_min - f1) / df, (f_max - f1) / df
		u1 = math.max(u1, math.min(a, b))
		u2 = math.min(u2, math.max(a, b))
	end

	if u1 > u2 then
		return nil
	end

	return u1, u2
end

-- ─────────────────────────────────────
function loris:draw_partial(g, partial, selected)
	local points = partial.breakpoints

	if #points == 0 then
		return
	end

	local w, h = self:get_size()

	local plot_w = w - 40
	local plot_h = h - 20
	local bottom = h - 14

	local t_min, t_max, f_min, f_max = self:view_bounds()
	local sx = plot_w / (t_max - t_min)
	local sy = plot_h / (f_max - f_min)

	local path, previous_level
	local previous = points[1]

	-- Group consecutive visible segments with the same amplitude level.
	for i = 2, #points do
		local bp = points[i]
		local t1, f1 = previous.time, previous.frequency
		local t2, f2 = bp.time, bp.frequency
		local u1, u2 = clip_segment(t1, f1, t2, f2, t_min, t_max, f_min, f_max)

		local level
		if u1 ~= nil then
			local amplitude = (previous.amplitude + bp.amplitude) * 0.5
			level = self:amplitude_level(amplitude)
		end

		if u1 == nil or level ~= previous_level or u1 > 0 then
			if path then
				local thickness = self:amplitude_style(g, previous_level, selected)
				g:stroke_path(path, thickness)
				path = nil
			end
		end

		if u1 ~= nil then
			local dt, df = t2 - t1, f2 - f1
			local start_t, start_f = t1 + dt * u1, f1 + df * u1
			local end_t, end_f = t1 + dt * u2, f1 + df * u2

			if not path then
				path = Path(28 + (start_t - t_min) * sx, bottom - (start_f - f_min) * sy)
				previous_level = level
			end

			path:line_to(28 + (end_t - t_min) * sx, bottom - (end_f - f_min) * sy)
		end

		previous = bp
	end

	if path then
		local thickness = self:amplitude_style(g, previous_level, selected)
		g:stroke_path(path, thickness)
	end

	if self.show_points or #points == 1 then
		for i = 1, #points do
			local bp = points[i]

			if bp.time >= t_min and bp.time <= t_max and bp.frequency >= f_min and bp.frequency <= f_max then
				local level = self:amplitude_level(bp.amplitude)
				local thickness = self:amplitude_style(g, level, selected)
				local radius = math.max(1, thickness * 0.5)

				local x = 28 + (bp.time - t_min) * sx
				local y = bottom - (bp.frequency - f_min) * sy

				g:fill_ellipse(x - radius, y - radius, radius * 2, radius * 2)
			end
		end
	end
end

-- ─────────────────────────────────────
function loris:paint(g)
	local w, h = self:get_size()

	g:set_color(255, 255, 255)
	g:fill_all()

	local left = 28
	local right = w - 12
	local top = 6
	local bottom = h - 14
	local font_size = 7

	local plot_w = right - left
	local plot_h = bottom - top

	local t_min, t_max, f_min, f_max = self:view_bounds()
	local time_span, freq_span = t_max - t_min, f_max - f_min
	local time_decimals = math.max(2, math.min(8, math.ceil(-math.log(time_span / 4, 10))))
	local freq_decimals = math.max(0, math.min(6, math.ceil(-math.log(freq_span / 4, 10))))
	local time_format = "%." .. time_decimals .. "f"
	local freq_format = "%." .. freq_decimals .. "f"

	-- Frequency grid
	for i = 0, 4 do
		local y = bottom - (i / 4) * plot_h
		local freq = f_min + (i / 4) * freq_span

		g:set_color(235, 235, 235)
		g:draw_line(left, y, right, y, 1)

		g:set_color(100, 100, 100)
		g:draw_text(string.format(freq_format, freq), 2, y - 4, 24, font_size)
	end

	-- Time grid
	for i = 0, 4 do
		local x = left + (i / 4) * plot_w
		local time = t_min + (i / 4) * time_span

		g:set_color(235, 235, 235)
		g:draw_line(x, top, x, bottom, 1)

		g:set_color(100, 100, 100)
		g:draw_text(string.format(time_format, time), x - 10, bottom + 2, 20, font_size)
	end

	-- Axes
	g:set_color(180, 180, 180)
	g:draw_line(left, top, left, bottom, 1)
	g:draw_line(left, bottom, right, bottom, 1)

	for i = 1, #self.partials do
		self:draw_partial(g, self.partials[i], false)
	end

	-- Selection rectangle
	if self.selection_rect ~= nil then
		local rect = self.selection_rect

		local x = math.min(rect.x1, rect.x2)
		local y = math.min(rect.y1, rect.y2)
		local rw = math.abs(rect.x2 - rect.x1)
		local rh = math.abs(rect.y2 - rect.y1)

		g:set_color(100, 100, 100)
		g:stroke_rect(x, y, rw, rh, 1)
	end
end

-- ─────────────────────────────────────
function loris:paint_layer_2(g)
	-- Keep the layer alive
	g:set_color(255, 255, 255)
	g:fill_rect(2, 2, 1, 1)

	for i in pairs(self.selected) do
		local partial = self.partials[i]

		if partial then
			self:draw_partial(g, partial, true)
		end
	end
end

-- ─────────────────────────────────────
function loris:paint_layer_3(g)
	-- Keep the layer alive
	g:set_color(255, 255, 255)
	g:fill_rect(2, 2, 1, 1)

	local rect = self.selection_rect

	if not rect then
		return
	end

	local x = math.min(rect.x1, rect.x2)
	local y = math.min(rect.y1, rect.y2)

	local w = math.abs(rect.x2 - rect.x1)
	local h = math.abs(rect.y2 - rect.y1)

	g:set_color(100, 100, 100)
	g:stroke_rect(x, y, w, h, 1)
end

-- ─────────────────────────────────────
function loris:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize(nil, self.get_args and self:get_args())
end
