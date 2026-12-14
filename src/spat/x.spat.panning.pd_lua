local panning = pd.Class:new():register("x.spat.panning")

-- ─────────────────────────────────────
function panning:initialize(_, args)
	self.inlets = 1
	self.outlets = 2
	self.repaint_sources = false
	self.selected = false
	self.plan_size = 200
	self.fig_size = 200
	self.sources_size = 3
	self.margin = 5
	self.yzview = false
	self.nspeakers = 0

	-- SAF / VST convention:
	-- +X = front
	-- +Y = left
	-- +Z = up
	--
	-- azimuth:
	--   0°   = front
	--   +90° = left
	--   -90° = right
	--   ±180 = back
	--
	-- elevation:
	--   +90° = up
	--   -90° = down

	local bg = pd.bg_color()
	local fg = pd.fg_color()

	self.colors = {
		background1 = bg,
		background2 = {
			bg[1] + (255 - bg[1]) * 0.08,
			bg[2] + (255 - bg[2]) * 0.08,
			bg[3] + (255 - bg[3]) * 0.08,
		},
		speakers = pd.sel_color(),
		lines = {
			fg[1] * 0.25 + bg[1] * 0.75,
			fg[2] * 0.25 + bg[2] * 0.75,
			fg[3] * 0.25 + bg[3] * 0.75,
		},
		text = fg,
		sources = pd.gop_color(),
		source_text = fg,
	}

	for i, arg in ipairs(args) do
		if arg == "-size" then
			self.plan_size = type(args[i + 1]) == "number" and args[i + 1] or 200
			self.fig_size = self.plan_size
		elseif arg == "-nsources" then
			self.sources_size = type(args[i + 1]) == "number" and args[i + 1] or 5
		elseif arg == "-yzview" then
			local yz = type(args[i + 1]) == "number" and args[i + 1] or 0
			self.yzview = (yz == 1)
		elseif arg == "-nspeakers" then
			self.nspeakers = args[i + 1]
		end
	end

	if self.yzview then
		self.fig_size = self.plan_size * 2
	end

	self.speakers_pos = {}
	self.sources = {}

	self:set_size(self.fig_size, self.plan_size)

	for i = 1, self.sources_size do
		self.sources[i] = self:create_newsource(i)
	end

	return true
end

-- ─────────────────────────────────────
function panning:get_max_radius()
	return (self.plan_size / 2) - self.margin
end

-- ─────────────────────────────────────
-- SAF spherical coordinates:
--
-- x = front/back
-- y = left/right
-- z = up/down
--
-- screen:
-- right  = +screenX
-- down   = +screenY
--
-- therefore:
-- screenX = -y
-- screenY = -x
--
function panning:spherical_to_cartesian(azi_deg, ele_deg, radius)
	local center = self.plan_size / 2

	local azi = math.rad(azi_deg)
	local ele = math.rad(ele_deg)

	local x3d = math.cos(ele) * math.cos(azi) * radius
	local y3d = math.cos(ele) * math.sin(azi) * radius
	local z3d = math.sin(ele) * radius

	local screen_x = center - y3d
	local screen_y = center - x3d
	local screen_z = center - z3d

	return screen_x, screen_y, screen_z
end

-- ─────────────────────────────────────
function panning:cartesian_to_spherical(screen_x, screen_y)
	local center = self.plan_size / 2
	local max_radius = self:get_max_radius()

	-- inverse screen mapping
	local y3d = -(screen_x - center)
	local x3d = -(screen_y - center)

	local radius = math.sqrt(x3d * x3d + y3d * y3d)

	if radius > max_radius and radius > 0 then
		local scale = max_radius / radius
		x3d = x3d * scale
		y3d = y3d * scale
		radius = max_radius
	end

	local azi = math.atan(y3d, x3d)

	local azi_deg = math.deg(azi)

	return azi_deg, 0, radius
end

-- ─────────────────────────────────────
function panning:get_yz_center()
	local ellipse_x = self.plan_size + self.margin
	local ellipse_width = self.plan_size - (2 * self.margin)

	local center_x = ellipse_x + (ellipse_width / 2)
	local center_y = self.margin + (ellipse_width / 2)

	return center_x, center_y, ellipse_width / 2
end

-- ─────────────────────────────────────
-- YZ view:
--
-- horizontal = Y axis
-- vertical   = Z axis
--
-- SAF:
-- +Y = left
-- +Z = up
--
-- screen:
-- +X = right
-- +Y = down
--
-- therefore:
-- screenX = -Y
-- screenY = -Z
--
function panning:spherical_to_yz_screen(azi_deg, ele_deg, radius)
	local center_x, center_y, base_radius = self:get_yz_center()

	radius = math.min(radius or base_radius, base_radius)

	local azi = math.rad(azi_deg)
	local ele = math.rad(ele_deg)

	local y3d = math.cos(ele) * math.sin(azi) * radius
	local z3d = math.sin(ele) * radius

	local x = center_x - y3d
	local y = center_y - z3d

	return x, y
end

-- ─────────────────────────────────────
function panning:create_newsource(i)
	local max_radius = self:get_max_radius()

	local angle_step = (math.pi * 2) / self.sources_size
	local angle = (i - 1) * angle_step

	local azi_deg = math.deg(angle)
	local ele_deg = 0

	local radius = max_radius * 0.9

	local x, y, z = self:spherical_to_cartesian(azi_deg, ele_deg, radius)

	return {
		i = i,

		x = x,
		y = y,
		z = z,

		azi = azi_deg,
		ele = ele_deg,

		size = 8,

		color = self.colors.sources,

		fill = false,
		selected = false,

		radius = radius,
		dis = radius / max_radius,
	}
end

-- ─────────────────────────────────────
function panning:update_args()
	local args = {}

	table.insert(args, "-size")
	table.insert(args, self.plan_size)

	table.insert(args, "-nsources")
	table.insert(args, self.sources_size)

	if self.yzview then
		table.insert(args, "-yzview")
		table.insert(args, 1)
	end

	table.insert(args, "-nspeakers")
	table.insert(args, self.nspeakers)

	self:set_args(args)
end

--╭─────────────────────────────────────╮
--│ METHODS │
--╰─────────────────────────────────────╯

function panning:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize("", {})
	self:repaint()
end

-- ─────────────────────────────────────
function panning:in_1_yzview(args)
	local enable = args[1] == 1

	self.yzview = enable

	if enable then
		self.fig_size = self.plan_size * 2
		self:set_size(self.fig_size, self.plan_size)
	else
		self.fig_size = self.plan_size
		self:set_size(self.plan_size, self.plan_size)
	end

	self:update_args()
	self:repaint()
end

-- ─────────────────────────────────────
function panning:in_1_numspeakers(args)
	local n = args[1]

	self.nspeakers = n
	self.speakers_pos = {}

	self:outlet(2, "numspeakers", { n })
	for i = 0, self.nspeakers - 1 do
		local azi = (360 / self.nspeakers) * i

		self.speakers_pos[i + 1] = {
			azi = azi,
			ele = 0,
			dis = 1.0,
		}

		self:outlet(2, "speaker", { i + 1, azi, 0 })
	end

	self:repaint()
	self:update_args()
end

-- ─────────────────────────────────────
function panning:in_1_speaker(args)
	local n = args[1]

	self.speakers_pos[n] = self.speakers_pos[n] or {}

	self.speakers_pos[n].azi = args[2]
	self.speakers_pos[n].ele = args[3]
	self.speakers_pos[n].dis = args[4] or 1.0

	self:outlet(2, "speaker", { n, args[2], args[3] })

	self:repaint()
	self:update_args()
end

-- ─────────────────────────────────────
function panning:in_1_source(args)
	local index = args[1]

	local azi_deg = args[2]
	local ele_deg = args[3]

	local dis = args[4] or 0.8

	if index > self.sources_size then
		self.sources_size = index
		self:in_1_sources({ index })
	end

	self:outlet(1, "source", {
		index,
		azi_deg,
		ele_deg,
	})

	local max_radius = self:get_max_radius()

	local radius = max_radius * dis

	local x, y, z = self:spherical_to_cartesian(azi_deg, ele_deg, radius)

	local source = self.sources[index]

	source.x = x
	source.y = y
	source.z = z

	source.azi = azi_deg
	source.ele = ele_deg

	source.radius = radius
	source.dis = dis

	self:update_args()
	self:repaint(2)
end

-- ─────────────────────────────────────
function panning:in_1_size(args)
	local old_size = self.plan_size
	local relation = args[1] / old_size

	self.plan_size = args[1]

	local width = self.yzview and (self.plan_size * 2) or self.plan_size

	self.fig_size = width

	self:set_size(width, self.plan_size)

	local new_max_radius = self:get_max_radius()

	for _, source in pairs(self.sources) do
		source.radius = source.radius * relation
		source.dis = source.radius / new_max_radius

		source.x, source.y, source.z = self:spherical_to_cartesian(source.azi, source.ele, source.radius)
	end

	self:update_args()
	self:repaint()
end

-- ─────────────────────────────────────
function panning:in_1_sources(args)
	local num = args[1]

	self.sources_size = num
	self.sources = {}

	for i = 1, num do
		self.sources[i] = self:create_newsource(i)
	end

	self:outlet(1, "num_sources", { num })

	self:repaint(2)
end

--╭─────────────────────────────────────╮
--│ MOUSE │
--╰─────────────────────────────────────╯
function panning:mouse_down(x, y)
	local selected = false

	self.drag_view = self.yzview and x >= self.plan_size and "yz" or "xy"

	for i, source in pairs(self.sources) do
		local sx, sy = source.x, source.y

		if self.drag_view == "yz" then
			sx, sy = self:spherical_to_yz_screen(source.azi, source.ele, source.radius)
		end

		local dx = x - sx
		local dy = y - sy
		local r = source.size / 2 + 3

		source.selected = not selected and dx * dx + dy * dy <= r * r
		source.fill = source.selected

		if source.selected then
			selected = true
		end
	end

	self:repaint(2)
	self:repaint(3)
end

-- ─────────────────────────────────────
function panning:mouse_drag(x, y)
	local max_radius = self:get_max_radius()
	local center = self.plan_size / 2
	local atan2 = math.atan2 or math.atan

	if max_radius <= 0 then
		return
	end

	for i, source in pairs(self.sources) do
		if source.selected then
			local azi_deg, ele_deg, radius

			if self.drag_view == "yz" then
				local azi = math.rad(source.azi)
				local ele = math.rad(source.ele)

				local depth = source.radius * math.cos(ele) * math.cos(azi)

				-- Convert mouse coordinates (invert horizontal axis)
				local lateral = center + self.plan_size - x
				local vertical = center - y

				-- Constrain mouse position to the circular area
				local distance = math.sqrt(lateral ^ 2 + vertical ^ 2)

				if distance > max_radius then
					lateral = lateral * max_radius / distance
					vertical = vertical * max_radius / distance
				end

				-- Adjust depth instead of restricting mouse movement
				local limit = math.sqrt(math.max(0, max_radius ^ 2 - lateral ^ 2 - vertical ^ 2))

				depth = math.max(-limit, math.min(limit, depth))

				-- Convert to spherical coordinates
				local horizontal = math.sqrt(depth ^ 2 + lateral ^ 2)

				radius = math.sqrt(horizontal ^ 2 + vertical ^ 2)
				azi_deg = math.deg(atan2(lateral, depth))
				ele_deg = math.deg(atan2(vertical, horizontal))
			else
				azi_deg, ele_deg, radius = self:cartesian_to_spherical(x, y)
			end

			source.x, source.y, source.z = self:spherical_to_cartesian(azi_deg, ele_deg, radius)

			source.azi = azi_deg
			source.ele = ele_deg
			source.radius = radius
			source.dis = radius / max_radius

			self:outlet(1, "source", {
				i,
				azi_deg,
				ele_deg,
				source.dis,
			})
		end
	end

	self:repaint(2)
	self:repaint(3)
end

-- ─────────────────────────────────────
function panning:mouse_up(_, _)
	self.drag_view = nil

	for _, source in pairs(self.sources) do
		source.selected = false
		source.fill = false
	end

	self:repaint(2)
	self:repaint(3)
end

--╭─────────────────────────────────────╮
--│                PAINT                │
--╰─────────────────────────────────────╯
function panning:paint(g)
	local old_radius = self:get_max_radius()
	local width, height = self:get_size()
	local columns = self.yzview and 2 or 1

	self.plan_size = math.floor(math.min(height, width / columns))

	local new_width = self.plan_size * columns
	local new_height = self.plan_size

	if width ~= new_width or height ~= new_height then
		self:set_size(new_width, new_height)
	end

	local size = self.plan_size
	local center = size / 2
	local radius = self:get_max_radius()
	local diameter = size - 2 * self.margin

	-- Update theme colors
	local bg = pd.bg_color()
	local fg = pd.fg_color()

	self.colors = {
		background1 = bg,
		background2 = {
			math.min(255, bg[1] + 8),
			math.min(255, bg[2] + 8),
			math.min(255, bg[3] + 8),
		},
		speakers = pd.sel_color(),
		lines = {
			fg[1] * 0.25 + bg[1] * 0.75,
			fg[2] * 0.25 + bg[2] * 0.75,
			fg[3] * 0.25 + bg[3] * 0.75,
		},
		text = fg,
		sources = pd.gop_color(),
		source_text = fg,
	}

	-- Update source positions after resizing
	if old_radius > 0 and old_radius ~= radius then
		for _, source in pairs(self.sources) do
			source.radius = source.radius * radius / old_radius
			source.x, source.y = self:spherical_to_cartesian(source.azi, source.ele, source.radius)
		end
	end

	-- Object outline (no fill)
	g:set_color(table.unpack(self.colors.background1))
	g:fill_all()

	-- Circular background
	g:set_color(table.unpack(self.colors.background2))
	g:fill_ellipse(self.margin, self.margin, diameter, diameter)

	-- Radial lines
	g:set_color(table.unpack(self.colors.lines))

	for angle = 0, 2 * math.pi, math.pi / 8 do
		local x = center + math.cos(angle) * radius
		local y = center + math.sin(angle) * radius

		g:draw_line(center, center, x, y, 1)
	end

	-- Concentric circles
	for i = 1, 4 do
		local r = radius * (i / 4)

		g:stroke_ellipse(center - r, center - r, r * 2, r * 2, 1)
	end

	-- Speakers
	for i = 1, self.nspeakers do
		local s = self.speakers_pos[i]

		if s then
			local x, y = self:spherical_to_cartesian(s.azi, s.ele, radius)

			g:set_color(table.unpack(self.colors.speakers))
			g:fill_ellipse(x - 3, y - 3, 6, 6)

			g:set_color(table.unpack(self.colors.text))
			g:draw_text(tostring(i), x + 5, y - 5, 30, 10)
		end
	end

	g:set_color(table.unpack(self.colors.text))
	g:draw_text("xy view", 2, 2, 60, 10)

	-- YZ view
	if self.yzview then
		local cx = size + center
		local cy = center
		g:set_color(table.unpack(self.colors.background2))
		g:fill_ellipse(size + self.margin, self.margin, diameter, diameter)
		g:set_color(table.unpack(self.colors.lines))

		-- View separator
		g:draw_line(size, 0, size, size, 1)

		-- Radial lines
		for angle = 0, 2 * math.pi, math.pi / 8 do
			local x = cx + math.cos(angle) * radius
			local y = cy + math.sin(angle) * radius
			g:draw_line(cx, cy, x, y, 1)
		end

		-- Concentric circles
		for i = 1, 4 do
			local r = radius * (i / 4)
			g:stroke_ellipse(cx - r, cy - r, r * 2, r * 2, 1)
		end

		g:set_color(table.unpack(self.colors.text))
		g:draw_text("yz view", size + 2, 2, 60, 10)
	end
end

-- ─────────────────────────────────────
function panning:paint_layer_2(g)
	local fg = pd.fg_color()
	local color = pd.gop_color()

	for i, source in pairs(self.sources) do
		if not source.selected then
			local x = source.x
			local y = source.y
			local size = source.size
			local r = size / 2

			g:set_color(table.unpack(source.color or color))
			g:stroke_ellipse(x - r, y - r, size, size, 1)

			g:set_color(table.unpack(fg))
			g:draw_text(tostring(i), x + r + 3, y - 5, 30, 10)

			if self.yzview then
				local yz_x, yz_y = self:spherical_to_yz_screen(source.azi, source.ele, source.radius)

				g:set_color(table.unpack(source.color or color))
				g:stroke_ellipse(yz_x - r, yz_y - r, size, size, 1)

				g:set_color(table.unpack(fg))
				g:draw_text(tostring(i), yz_x + r + 3, yz_y - 5, 30, 10)
			end
		end
	end
end

-- ─────────────────────────────────────
function panning:paint_layer_3(g)
	local fg = pd.fg_color()
	local color = pd.gop_color()

	for i, source in pairs(self.sources) do
		if source.selected then
			local x = source.x
			local y = source.y
			local size = source.size
			local r = size / 2

			g:set_color(table.unpack(source.color or color))
			g:fill_ellipse(x - r, y - r, size, size)
			g:stroke_ellipse(x - r, y - r, size, size, 1)

			g:set_color(table.unpack(fg))
			g:draw_text(string.format("%d %.0f° %.0f°", i, source.azi, source.ele), x + r + 3, y - 5, 120, 10)

			if self.yzview then
				local yz_x, yz_y = self:spherical_to_yz_screen(source.azi, source.ele, source.radius)
				g:set_color(table.unpack(source.color or color))
				g:fill_ellipse(yz_x - r, yz_y - r, size, size)
				g:stroke_ellipse(yz_x - r, yz_y - r, size, size, 1)
				g:set_color(table.unpack(fg))
				g:draw_text(tostring(i), yz_x + r + 3, yz_y - 5, 30, 10)
			end
		end
	end
end
