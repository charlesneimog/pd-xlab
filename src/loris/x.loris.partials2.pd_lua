local loris = pd.Class:new():register("x.loris.partials")
local dddd = require("dddd")
local theme = require("xlab_theme")

local AMP_LEVELS = 32
local AMP_RANGE_DB = 70

-- ─────────────────────────────────────
function loris:initialize(name, args)
	args = args or {}
	self.inlets = 1
	self.outlets = 1

	self:in_1_begin()
	self.max_time = 1
	self.max_frequency = 1
	self.show_points = false

	self:set_size(args[1] or 600, args[2] or 300)

	return true
end

-- ─────────────────────────────────────
function loris:in_1_begin()
	self.selected = {}
	self.selection_rect = nil
	self.zoom = nil

	self.partials = {}
	self.current = nil

	self.max_time = 0
	self.max_frequency = 0
	self.max_amplitude = 0
end

-- ─────────────────────────────────────
function loris:finite(value)
	return type(value) == "number" and value == value and math.abs(value) < math.huge
end

-- ─────────────────────────────────────
function loris:extend_bounds(bounds, points)
	local min_time = bounds.min_time or math.huge
	local max_time = bounds.max_time or -math.huge
	local min_frequency = bounds.min_frequency or math.huge
	local max_frequency = bounds.max_frequency or -math.huge

	for _, bp in ipairs(points) do
		min_time = math.min(min_time, bp.time)
		max_time = math.max(max_time, bp.time)
		min_frequency = math.min(min_frequency, bp.frequency)
		max_frequency = math.max(max_frequency, bp.frequency)
	end

	bounds.min_time, bounds.max_time = min_time, max_time
	bounds.min_frequency, bounds.max_frequency = min_frequency, max_frequency
	return bounds
end

-- ─────────────────────────────────────
function loris:contains(bounds, bp)
	return bp.time >= bounds.min_time
		and bp.time <= bounds.max_time
		and bp.frequency >= bounds.min_frequency
		and bp.frequency <= bounds.max_frequency
end

-- ─────────────────────────────────────
-- Limit the visible fraction of a line segment along one axis.
function loris:clip_axis(start, finish, low, high, first, last)
	if start >= low and start <= high and finish >= low and finish <= high then
		return first, last
	end
	if (start < low and finish < low) or (start > high and finish > high) then
		return
	end

	local change = finish - start
	local a, b = (low - start) / change, (high - start) / change
	first = math.max(first, math.min(a, b))
	last = math.min(last, math.max(a, b))
	if first <= last then
		return first, last
	end
end

-- ─────────────────────────────────────
function loris:clip_segment(a, b, bounds)
	local first, last = self:clip_axis(a.time, b.time, bounds.min_time, bounds.max_time, 0, 1)
	if first then
		return self:clip_axis(a.frequency, b.frequency, bounds.min_frequency, bounds.max_frequency, first, last)
	end
end

-- ─────────────────────────────────────
function loris:interpolate(a, b, fraction)
	return (1 - fraction) * a + fraction * b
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
	-- A removed partial can still have breakpoint messages in flight.
	if self.current == false then
		return
	end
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
		self.max_frequency = math.max(self.max_frequency, bp.frequency)
		self.max_amplitude = math.max(self.max_amplitude, bp.amplitude)
	end
end

-- ─────────────────────────────────────
function loris:in_1_dddd(atoms)
	local dddd = dddd:new_from_id(self, atoms[1])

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
	local max_time, max_frequency, max_amplitude = 0, 0, 0

	for i, partial in ipairs(data) do
		if type(partial) ~= "table" or type(partial.breakpoints) ~= "table" then
			self:error("[x.loris.partials] invalid partial " .. i)
			return
		end

		-- Copy the outer list so deleting a partial does not change the input.
		partials[i] = partial

		for j, bp in ipairs(partial.breakpoints) do
			if
				type(bp) ~= "table"
				or not self:finite(bp.time)
				or not self:finite(bp.frequency)
				or not self:finite(bp.amplitude)
			then
				self:error("[x.loris.partials] invalid breakpoint " .. i .. ":" .. j)
				return
			end

			max_time = math.max(max_time, bp.time)
			max_frequency = math.max(max_frequency, bp.frequency)
			max_amplitude = math.max(max_amplitude, bp.amplitude)
		end
	end

	self:in_1_begin()
	self.partials = partials
	self.max_time = max_time
	self.max_frequency = max_frequency
	self.max_amplitude = max_amplitude

	self:in_1_finish()
end

-- ─────────────────────────────────────
function loris:plot_view()
	local w, h = self:get_size()
	local zoom = self.zoom or {}
	local width = math.max(w - 40, 1)
	local height = math.max(h - 20, 1)
	local view = {
		left = 28,
		top = 6,
		right = 28 + width,
		bottom = 6 + height,
		width = width,
		height = height,
		min_time = zoom.min_time or 0,
		max_time = zoom.max_time or math.max(self.max_time, 0.001),
		min_frequency = zoom.min_frequency or 0,
		max_frequency = zoom.max_frequency or math.max(self.max_frequency, 1),
		visible = zoom.visible,
		clipped = self.zoom ~= nil,
	}
	view.time_span = view.max_time - view.min_time
	view.frequency_span = view.max_frequency - view.min_frequency
	return view
end

-- ─────────────────────────────────────
function loris:output_selected()
	local partials = {}

	for i, partial in ipairs(self.partials) do
		if self.selected[i] then
			partials[#partials + 1] = partial
		end
	end

	local data = dddd:new_from_table(self, partials)
	data:output(1)
end

-- ─────────────────────────────────────
function loris:set_selection(selected)
	self.selected = selected
	self.selection_rect = nil
	self:repaint(2)
	self:repaint(3)
	self:output_selected()
end

-- ─────────────────────────────────────
function loris:select_rect(rect)
	local x1 = math.min(rect.x1, rect.x2)
	local x2 = math.max(rect.x1, rect.x2)
	local y1 = math.min(rect.y1, rect.y2)
	local y2 = math.max(rect.y1, rect.y2)

	if x2 - x1 < 3 and y2 - y1 < 3 then
		x1 = x1 - 5
		x2 = x2 + 5
		y1 = y1 - 5
		y2 = y2 + 5
	end

	local view = self:plot_view()
	local selected = {}
	x1, x2 = math.max(x1, view.left), math.min(x2, view.right)
	y1, y2 = math.max(y1, view.top), math.min(y2, view.bottom)
	if x1 > x2 or y1 > y2 then
		return selected
	end

	local bounds = {
		min_time = self:interpolate(view.min_time, view.max_time, (x1 - view.left) / view.width),
		max_time = self:interpolate(view.min_time, view.max_time, (x2 - view.left) / view.width),
		min_frequency = self:interpolate(view.min_frequency, view.max_frequency, (view.bottom - y2) / view.height),
		max_frequency = self:interpolate(view.min_frequency, view.max_frequency, (view.bottom - y1) / view.height),
	}

	for i, partial in ipairs(self.partials) do
		if not view.visible or view.visible[i] then
			local previous
			for _, bp in ipairs(partial.breakpoints) do
				if
					self:contains(bounds, bp) or (view.clipped and previous and self:clip_segment(previous, bp, bounds))
				then
					selected[i] = true
					break
				end
				previous = bp
			end
		end
	end
	return selected
end

-- ─────────────────────────────────────
function loris:select_by(atoms, matches)
	local threshold = atoms[1]
	if #atoms ~= 1 or not self:finite(threshold) then
		self:error("[x.loris.partials] expected one finite selection threshold")
		return
	end

	local selected = {}
	for i, partial in ipairs(self.partials) do
		local points = partial.breakpoints
		if #points > 0 and matches(self, self:extend_bounds({}, points), threshold) then
			selected[i] = true
		end
	end
	self:set_selection(selected)
end

function loris:duration_below(bounds, seconds)
	return bounds.max_time - bounds.min_time < seconds
end

function loris:duration_above(bounds, seconds)
	return bounds.max_time - bounds.min_time > seconds
end

function loris:frequency_above(bounds, hz)
	return bounds.min_frequency > hz
end

function loris:frequency_below(bounds, hz)
	return bounds.max_frequency < hz
end

function loris:in_1_select_smaller_then(atoms)
	self:select_by(atoms, self.duration_below)
end

function loris:in_1_select_greater_then(atoms)
	self:select_by(atoms, self.duration_above)
end

function loris:in_1_select_above(atoms)
	self:select_by(atoms, self.frequency_above)
end

function loris:in_1_select_below(atoms)
	self:select_by(atoms, self.frequency_below)
end

-- ─────────────────────────────────────
function loris:in_1_zoom_freq(atoms)
	local low, high = atoms[1], atoms[2]
	if #atoms ~= 2 or not self:finite(low) or not self:finite(high) or not self:finite(high - low) or low >= high then
		self:error("[x.loris.partials] zoom_freq expects increasing frequency bounds in Hz")
		return
	end

	local zoom = self.zoom or {}
	zoom.min_frequency, zoom.max_frequency = low, high
	self.zoom = zoom
	self:repaint()
end

loris.in_1_zoomfreq = loris.in_1_zoom_freq

function loris:fit_range(low, high, padding)
	if low < high then
		return low, high
	end
	padding = math.max(padding, math.abs(low) * 1e-6)
	return low - padding, high + padding
end

-- ─────────────────────────────────────
function loris:in_1_zoom_selection()
	if next(self.selected) == nil then
		return
	end

	local zoom = { visible = {} }
	for i in pairs(self.selected) do
		self:extend_bounds(zoom, self.partials[i].breakpoints)
		zoom.visible[i] = true
	end

	zoom.min_time, zoom.max_time = self:fit_range(zoom.min_time, zoom.max_time, 0.02)
	zoom.min_frequency, zoom.max_frequency = self:fit_range(zoom.min_frequency, zoom.max_frequency, 2)
	self.zoom = zoom
	self:repaint()
end

loris.in_1_zoom = loris.in_1_zoom_selection

-- ─────────────────────────────────────
function loris:in_1_resetzoom()
	self.zoom = nil
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_finish()
	self.current = nil
	self.max_time = math.max(self.max_time, 0.001)
	self.max_frequency = math.max(self.max_frequency, 1)
	self:repaint()
	self:outlet(1, "bang", {})
end

-- ─────────────────────────────────────
function loris:in_1_clear()
	self:in_1_begin()
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_remove()
	if next(self.selected) == nil then
		return
	end

	local partials = self.partials
	local count = #partials
	local visible = self.zoom and self.zoom.visible
	local remaining_visible = visible and {}
	local write = 1

	for read = 1, count do
		if self.selected[read] then
			if self.current == partials[read] then
				self.current = false
			end
		else
			partials[write] = partials[read]
			if remaining_visible then
				remaining_visible[write] = visible[read]
			end
			write = write + 1
		end
	end

	for i = write, count do
		partials[i] = nil
	end

	self.selected = {}
	if remaining_visible then
		if next(remaining_visible) then
			self.zoom.visible = remaining_visible
		else
			self.zoom = nil
		end
	end
	self:repaint()
end

loris.in_1_delete = loris.in_1_remove

-- ─────────────────────────────────────
function loris:in_1_dots(atoms)
	self.show_points = atoms[1] == 1
	self:repaint()
end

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
function loris:amplitude_style(g, level, selected, view)
	local a = (level / (AMP_LEVELS - 1)) ^ 1.3
	local minimum = selected and 0.2 or 0.08
	g:set_color(theme.mix(view.background, view.trace_color, minimum + (1 - minimum) * a))
	return 0.8 + 1.4 * a + (selected and 0.3 or 0)
end

-- ─────────────────────────────────────
function loris:plot_position(view, time, frequency)
	local x = (time - view.min_time) / view.time_span
	local y = (frequency - view.min_frequency) / view.frequency_span
	return view.left + x * view.width, view.bottom - y * view.height
end

-- ─────────────────────────────────────
function loris:clipped_position(view, a, b, fraction)
	local time = self:interpolate(a.time, b.time, fraction)
	local frequency = self:interpolate(a.frequency, b.frequency, fraction)
	return self:plot_position(
		view,
		math.max(view.min_time, math.min(view.max_time, time)),
		math.max(view.min_frequency, math.min(view.max_frequency, frequency))
	)
end

-- ─────────────────────────────────────
function loris:stroke_partial_path(g, path, level, selected, view)
	if path then
		local thickness = self:amplitude_style(g, level, selected, view)
		g:stroke_path(path, thickness)
	end
end

-- ─────────────────────────────────────
function loris:draw_partial(g, partial, selected, view)
	local points = partial.breakpoints

	if #points == 0 then
		return
	end

	local path, previous_level
	local previous = points[1]

	-- Group consecutive segments with the same amplitude level.
	-- Start a new path after any gap outside the view.
	for i = 2, #points do
		local bp = points[i]
		local first, last = 0, 1
		if view.clipped then
			first, last = self:clip_segment(previous, bp, view)
		end

		if first then
			local amplitude = (previous.amplitude + bp.amplitude) * 0.5
			local level = self:amplitude_level(amplitude)
			if not path or level ~= previous_level then
				self:stroke_partial_path(g, path, previous_level, selected, view)
				local x, y
				if first == 0 then
					x, y = self:plot_position(view, previous.time, previous.frequency)
				else
					x, y = self:clipped_position(view, previous, bp, first)
				end
				path = Path(x, y)
				previous_level = level
			end

			if last == 1 then
				path:line_to(self:plot_position(view, bp.time, bp.frequency))
			else
				path:line_to(self:clipped_position(view, previous, bp, last))
				self:stroke_partial_path(g, path, previous_level, selected, view)
				path = nil
			end
		else
			self:stroke_partial_path(g, path, previous_level, selected, view)
			path = nil
		end

		previous = bp
	end
	self:stroke_partial_path(g, path, previous_level, selected, view)

	if self.show_points or #points == 1 then
		for _, bp in ipairs(points) do
			if not view.clipped or self:contains(view, bp) then
				local level = self:amplitude_level(bp.amplitude)
				local thickness = self:amplitude_style(g, level, selected, view)
				local radius = math.max(1, thickness * 0.5)
				local x, y = self:plot_position(view, bp.time, bp.frequency)

				g:fill_ellipse(x - radius, y - radius, radius * 2, radius * 2)
			end
		end
	end
end

-- ─────────────────────────────────────
function loris:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize(nil, self.get_args and self:get_args())
end

-- ─────────────────────────────────────
function loris:mouse_down(x, y)
	self.selected = {}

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
	local rect = self.selection_rect
	if not rect then
		return
	end

	rect.x2 = x
	rect.y2 = y
	self:set_selection(self:select_rect(rect))
end

-- ─────────────────────────────────────
function loris:paint(g)
	local view = self:plot_view()
	view.background = pd.bg_color()
	view.trace_color = pd.fg_color()
	local grid_color = { theme.mix(view.background, view.trace_color, 0.1) }
	local label_color = { theme.mix(view.background, view.trace_color, 0.72) }

	g:set_color(table.unpack(view.background))
	g:fill_all()

	local left, right = view.left, view.right
	local top, bottom = view.top, view.bottom
	local font_size = 7

	local time_format = view.clipped and "%.4g" or "%.2f"
	local frequency_format = view.clipped and "%.5g" or "%.0f"

	-- Frequency grid
	for i = 0, 4 do
		local y = bottom - (i / 4) * view.height
		local freq = self:interpolate(view.min_frequency, view.max_frequency, i / 4)

		g:set_color(table.unpack(grid_color))
		g:draw_line(left, y, right, y, 1)

		g:set_color(table.unpack(label_color))
		g:draw_text(string.format(frequency_format, freq), 2, y - 4, 24, font_size)
	end

	-- Time grid
	for i = 0, 4 do
		local x = left + (i / 4) * view.width
		local time = self:interpolate(view.min_time, view.max_time, i / 4)

		g:set_color(table.unpack(grid_color))
		g:draw_line(x, top, x, bottom, 1)

		g:set_color(table.unpack(label_color))
		g:draw_text(string.format(time_format, time), x - 10, bottom + 2, 20, font_size)
	end

	-- Axes
	g:set_color(theme.mix(view.background, view.trace_color, 0.4))
	g:draw_line(left, top, left, bottom, 1)
	g:draw_line(left, bottom, right, bottom, 1)

	for i, partial in ipairs(self.partials) do
		if not view.visible or view.visible[i] then
			self:draw_partial(g, partial, false, view)
		end
	end
end

-- ─────────────────────────────────────
function loris:paint_layer_2(g)
	local view = self:plot_view()
	view.background = pd.bg_color()
	view.trace_color = pd.sel_color()

	-- Keep the layer alive
	g:set_color(table.unpack(view.background))
	g:fill_rect(2, 2, 1, 1)

	for i in pairs(self.selected) do
		local partial = self.partials[i]

		if partial and (not view.visible or view.visible[i]) then
			self:draw_partial(g, partial, true, view)
		end
	end
end

-- ─────────────────────────────────────
function loris:paint_layer_3(g)
	-- Keep the layer alive
	g:set_color(table.unpack(pd.bg_color()))
	g:fill_rect(2, 2, 1, 1)

	local rect = self.selection_rect

	if not rect then
		return
	end

	local x = math.min(rect.x1, rect.x2)
	local y = math.min(rect.y1, rect.y2)

	local w = math.abs(rect.x2 - rect.x1)
	local h = math.abs(rect.y2 - rect.y1)

	g:set_color(table.unpack(pd.sel_color()))
	g:stroke_rect(x, y, w, h, 1)
end
