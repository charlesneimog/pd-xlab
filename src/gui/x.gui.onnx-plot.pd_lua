local lplot = pd.Class:new():register("x.gui.onnx-plot")
local theme = require("xlab_theme")

-- ─────────────────────────────────────
function lplot:initialize(_, args)
	self.inlets = 1
	self.args = args

	self.tick_ms = 50
	self.tick_count = 0

	-- distance between samples
	self.dx_per_tick = 2

	-- visual scroll speed (NEW)
	-- lower = slower graph
	-- higher = faster graph
	self.scroll_speed = 0.25
	self.scroll_offset = 0

	-- maximum stored samples
	self.max_points = 4096

	if #args >= 2 then
		self.width = args[1]
		self.height = args[2]
	else
		self.width = 400
		self.height = 100
	end

	-- optional 3rd arg = scroll speed
	if #args >= 3 then
		self.scroll_speed = tonumber(args[3]) or 0.25
	end

	self:set_size(self.width, self.height)

	self.draws = {}
	self.series_count = 0

	self.current_max_category_name = ""
	self.current_max_category_value = 0

	return true
end

-- ─────────────────────────────────────
function lplot:postinitialize()
	self.clock = pd.Clock:new():register(self, "tick")
	self.clock:delay(self.tick_ms)
end

-- ─────────────────────────────────────
function lplot:tick()
	self.tick_count = self.tick_count + 1

	-- smooth visual scrolling
	self.scroll_offset = self.scroll_offset + self.scroll_speed

	-- prevent overflow
	if self.scroll_offset >= self.dx_per_tick then
		self.scroll_offset = self.scroll_offset - self.dx_per_tick
	end

	self:repaint()

	if self.clock then
		self.clock:delay(self.tick_ms)
	end
end

-- ─────────────────────────────────────
function lplot:properties(p)
	local colors = { pd.sel_color(), pd.gop_color(), pd.fg_color() }

	p:new_frame("Colors", self.series_count)

	for name, draw in pairs(self.draws) do
		local method = "update_color_" .. draw.index

		self[method] = function(obj, color)
			obj.draws[name].color = color
			obj:repaint()
		end

		p:add_color(name, method, draw.color or theme.series_color(colors, draw.index))
	end
end

-- ─────────────────────────────────────
-- CHANGE SPEED AT RUNTIME
-- example:
-- [speed 0.1(
-- [speed 1.0(
-- ─────────────────────────────────────
function lplot:in_1_speed(args)
	local v = tonumber(args[1])
	if not v then
		return
	end
	self.scroll_speed = math.max(0.01, v)
end

-- ─────────────────────────────────────
function lplot:in_1(sel, args)
	if #args > 1 then
		self:error("Just possible to render float")
		return
	end

	local raw = args[1]
	local isbang = raw == "bang"

	if raw ~= "bang" and raw > self.current_max_category_value then
		self.current_max_category_name = sel
		self.current_max_category_value = raw
	end

	local val = tonumber(raw) or 0
	val = math.max(0, math.min(1, val))

	-- ensure selector exists
	if not self.draws[sel] then
		self.draws[sel] = {
			index = self.series_count,
			points = {},
			count_since_last_draw = 0,
		}
		self.series_count = self.series_count + 1
	end

	local draw = self.draws[sel]

	if isbang then
		local max_len = 0

		for _, d in pairs(self.draws) do
			if #d.points > max_len then
				max_len = #d.points
			end
		end

		while #draw.points < max_len do
			table.insert(draw.points, 0)
		end

		table.insert(draw.points, 1)
	else
		table.insert(draw.points, val)
	end

	draw.count_since_last_draw = draw.count_since_last_draw + 1

	-- fixed-size buffer
	if #draw.points > self.max_points then
		table.remove(draw.points, 1)
	end

	-- synchronize lengths
	local max_len = 0

	for _, d in pairs(self.draws) do
		if #d.points > max_len then
			max_len = #d.points
		end
	end

	for _, d in pairs(self.draws) do
		local last_val = d.points[#d.points] or 0

		while #d.points < max_len do
			table.insert(d.points, last_val)
		end
	end
end

-- ─────────────────────────────────────
function lplot:paint(g)
	g:set_color(table.unpack(pd.bg_color()))
	g:fill_all()

	local margin = 5
	local line_height = 8
	local y_text = margin
	local w, h = self:get_size()
	local colors = { pd.sel_color(), pd.gop_color(), pd.fg_color() }

	for sel, draw in pairs(self.draws) do
		local col = draw.color or theme.series_color(colors, draw.index)
		g:set_color(table.unpack(col))
		local name = sel:sub(1, 8)
		name = name .. string.rep(" ", 8 - #name)
		g:draw_text(name, margin, y_text, 200, 3)
		y_text = y_text + line_height

		if sel == self.current_max_category_name then
			g:draw_text(name, w - (9 * margin), margin, 200, 8)

			self.current_max_category_value = 0
		end

		-- hold last value if no new data
		if draw.count_since_last_draw == 0 then
			local last = draw.points[#draw.points] or 0
			table.insert(draw.points, last)
			if #draw.points > self.max_points then
				table.remove(draw.points, 1)
			end
		end

		local x = self.width - margin - self.scroll_offset
		local prev_x = nil
		local prev_y = nil
		draw.count_since_last_draw = 0

		for i = #draw.points, 1, -1 do
			local y = margin + (1 - draw.points[i]) * (self.height - 2 * margin)
			if prev_x then
				g:draw_line(x, y, prev_x, prev_y, 1)
			end

			prev_x = x
			prev_y = y
			x = x - self.dx_per_tick
			if x < margin then
				break
			end
		end
	end
end

-- -- ─────────────────────────────────────
-- function lplot:in_1_reload()
-- 	if self.clock then
-- 		pcall(function()
-- 			self.clock:destruct()
-- 		end)
--
-- 		self.clock = nil
-- 	end
--
-- 	self:dofilex(self._scriptname)
-- 	self:initialize("x.gui.onnx-plot", self.args)
-- 	self:postinitialize()
-- end
