local rider = pd.Class:new():register("x.fun.line-rider")

local RADIUS = 6
local CONTACT_GAP = 0.002
local CONTACT_PROBE = 0.025
local RELEASE_PROBE = 0.25
local CELL_SIZE = 48
local VIEW_MARGIN = 26
local FRAME = 1000 / 60
local STEPS = 4
local DT = FRAME / (1000 * STEPS)
local TURN_BLEND = 1 - math.exp(-DT / 0.045)
local EPS = 1e-7

local sqrt, abs, min, max = math.sqrt, math.abs, math.min, math.max
local floor, ceil = math.floor, math.ceil
local atan2 = math.atan2 or math.atan

local DEMO_ANCHORS = {
	{ 0.06, 0.15 },
	{ 0.17, 0.23 },
	{ 0.31, 0.65 },
	{ 0.43, 0.76 },
	{ 0.55, 0.64 },
	{ 0.64, 0.58 },
	{ 0.77, 0.79 },
	{ 0.90, 0.82 },
	{ 0.97, 0.90 },
}

local SKIS = {
	{ { -13, -5 }, { 9, -5 }, { 14, -2 } },
	{ { -10, -2 }, { -6, 2 }, { 5, 2 }, { 9, -2 } },
}

local FIGURE = {
	{ { -4, 3 }, { -2, 13 }, { 0, 17 } },
	{ { -4, 3 }, { 5, 7 }, { 9, -1 } },
	{ { -2, 12 }, { 5, 10 }, { 10, 8 } },
}

-- ─────────────────────────────────────
function rider:initialize(_, atoms)
	self.inlets = 1
	self.outlets = 2
	self.w = max(420, self:finite_number(atoms[1]) or 760)
	self.h = max(220, self:finite_number(atoms[2]) or 420)
	self.rows = floor(self.h / CELL_SIZE) + 1
	self.gravity = 480
	self.friction = 0.12
	self.dark = false
	self.clock = pd.Clock:new():register(self, "tick")
	self:load_demo()
	self:set_size(self.w, self.h)
	return true
end

-- ─────────────────────────────────────
function rider:in_1_bang()
	self:in_1_play()
end

-- ─────────────────────────────────────
function rider:in_1_play()
	if self.running then
		return
	end
	self:finish_stroke()
	if self.finished then
		self:reset()
		self:repaint()
	elseif self.spawn_mode then
		self.spawn_mode = false
		self:repaint(2)
	end
	self:follow_rider()
	self.running = true
	self.clock:delay(FRAME)
	self:report_motion(true)
end

-- ─────────────────────────────────────
function rider:in_1_pause()
	self:pause()
end

-- ─────────────────────────────────────
function rider:in_1_reset()
	self:finish_stroke()
	self:reset()
	if not self:follow_rider() then
		self:repaint()
	end
end

-- ─────────────────────────────────────
function rider:in_1_clear()
	self.strokes, self.grid, self.stroke = {}, {}, nil
	self.view_x, self.rightmost_view = 0, 0
	self:set_spawn(40, 26)
end

-- ─────────────────────────────────────
function rider:in_1_undo()
	if self.stroke then
		self.stroke = nil
	elseif #self.strokes > 0 then
		table.remove(self.strokes)
		self.grid = {}
		for _, stroke in ipairs(self.strokes) do
			self:index_stroke(stroke)
		end
	end
	self:reset()
	self:repaint()
end

-- ─────────────────────────────────────
function rider:in_1_next()
	self:move_view(self.w / 2)
end

-- ─────────────────────────────────────
function rider:in_1_prev()
	self:move_view(-self.w / 2)
end

-- ─────────────────────────────────────
function rider:in_1_demo()
	self:load_demo()
	self:repaint()
end

-- ─────────────────────────────────────
function rider:in_1_gravity(atoms)
	self.gravity = max(0, self:finite_number(atoms[1]) or self.gravity)
end

-- ─────────────────────────────────────
function rider:in_1_friction(atoms)
	self.friction = max(0, self:finite_number(atoms[1]) or self.friction)
end

-- ─────────────────────────────────────
function rider:in_1_dark(atoms)
	self.dark = tonumber(atoms[1]) == 1
	self:repaint()
end

-- ─────────────────────────────────────
function rider:in_1_spawn(atoms)
	local x = self:finite_number(atoms[1])
	local y = self:finite_number(atoms[2])
	if #atoms == 0 then
		self:finish_stroke()
		self:pause()
		self.spawn_mode = not self.spawn_mode
		self:repaint(2)
	elseif x and y then
		self:finish_stroke()
		self:set_spawn(x, y)
	end
end

-- ─────────────────────────────────────
function rider:finalize()
	self.clock:destruct()
	self.clock = nil
end

-- ─────────────────────────────────────
function rider:finite_number(value)
	local number = tonumber(value)
	if number and abs(number) < math.huge then
		return number
	end
end

-- ─────────────────────────────────────
function rider:pause()
	self.running = false
	self.clock:unset()
end

-- ─────────────────────────────────────
function rider:reset()
	self:pause()
	self.spawn_mode = false
	self.finished = false
	self.x, self.y = self.spawn_x, self.spawn_y
	self.vx, self.vy = 0, 0
	self.angle, self.contact_angle = 0, 0
	self.contact_nx, self.contact_ny = 0, -1
	self.skiing = false
end

-- ─────────────────────────────────────
function rider:set_spawn(x, y)
	self.spawn_x, self.spawn_y = x, y
	self:reset()
	self:repaint()
end

-- ─────────────────────────────────────
function rider:set_view(x)
	x = max(0, min(x, self.rightmost_view))
	if x ~= self.view_x then
		self.view_x = x
		self:repaint()
		return true
	end
end

-- ─────────────────────────────────────
function rider:move_view(distance)
	local x = max(0, self.view_x + distance)
	if x == self.view_x then
		return
	end
	self:finish_stroke()
	self:pause()
	self.rightmost_view = max(self.rightmost_view, x)
	self:set_view(x)
end

-- ─────────────────────────────────────
function rider:follow_rider()
	local half = self.w / 2
	local x = self.x - self.view_x
	if x < VIEW_MARGIN then
		return self:set_view(floor((self.x - VIEW_MARGIN) / half) * half)
	elseif x > self.w - VIEW_MARGIN then
		return self:set_view(floor((self.x + VIEW_MARGIN) / half) * half - half)
	end
end

-- ─────────────────────────────────────
function rider:load_demo()
	local points = {}
	for i = 1, #DEMO_ANCHORS - 1 do
		local a, b = DEMO_ANCHORS[i], DEMO_ANCHORS[i + 1]
		for j = 0, 15 do
			local t = j / 16
			local u = t * t * (3 - 2 * t)
			points[#points + 1] = {
				(a[1] + (b[1] - a[1]) * t) * self.w,
				(a[2] + (b[2] - a[2]) * u) * self.h,
			}
		end
	end
	local last = DEMO_ANCHORS[#DEMO_ANCHORS]
	points[#points + 1] = { last[1] * self.w, last[2] * self.h }
	self.strokes, self.grid, self.stroke = { points }, {}, nil
	self.view_x, self.rightmost_view = 0, 0
	self:index_stroke(points)
	self.spawn_x = points[1][1] + 10
	self.spawn_y = max(26, points[1][2] - 22)
	self:reset()
end

-- ─────────────────────────────────────
function rider:append_point(stroke, x, y)
	local last = stroke[#stroke]
	local dx, dy = x - last[1], y - last[2]
	if dx * dx + dy * dy >= EPS * EPS then
		stroke[#stroke + 1] = { x, y }
	end
end

-- ─────────────────────────────────────
function rider:sample_stroke(x, y, min_distance)
	local stroke = self.stroke
	x = self.view_x + max(0, min(x, self.w))
	y = max(0, min(y, self.h))
	local tip = stroke.tip
	local dx, dy = x - tip[1], y - tip[2]
	local length = sqrt(dx * dx + dy * dy)
	if length < min_distance then
		return false
	end

	local previous = stroke.previous
	if previous then
		-- Round each corner with a quadratic that meets both straight sections.
		local ux, uy = tip[1] - previous[1], tip[2] - previous[2]
		local incoming = sqrt(ux * ux + uy * uy)
		local trim = min(incoming / 2, length / 2, 12)
		local ax, ay = tip[1] - ux * trim / incoming, tip[2] - uy * trim / incoming
		local bx, by = tip[1] + dx * trim / length, tip[2] + dy * trim / length
		self:append_point(stroke, ax, ay)

		-- Sample until the chords approximate the curve within a quarter pixel.
		local cx, cy = ax + bx - 2 * tip[1], ay + by - 2 * tip[2]
		local samples = max(1, ceil(sqrt(sqrt(cx * cx + cy * cy))))
		for i = 1, samples do
			local t = i / samples
			local u = 1 - t
			self:append_point(
				stroke,
				u * u * ax + 2 * u * t * tip[1] + t * t * bx,
				u * u * ay + 2 * u * t * tip[2] + t * t * by
			)
		end
	end

	stroke.previous, stroke.tip = tip, { x, y }
	return true
end

-- ─────────────────────────────────────
function rider:finish_stroke()
	local stroke = self.stroke
	if not stroke then
		return
	end
	self.stroke = nil
	if stroke.previous then
		self:append_point(stroke, stroke.tip[1], stroke.tip[2])
		stroke.previous, stroke.tip = nil, nil
		self.strokes[#self.strokes + 1] = stroke
		self:index_stroke(stroke)
		self:repaint()
	end
end

-- ─────────────────────────────────────
function rider:index_stroke(stroke)
	local left, right = stroke[1][1], stroke[1][1]
	for i = 2, #stroke do
		local a, b = stroke[i - 1], stroke[i]
		local dx, dy = b[1] - a[1], b[2] - a[2]
		local length = sqrt(dx * dx + dy * dy)
		local tx, ty = dx / length, dy / length
		local nx, ny = ty, -tx
		if ny > 0 then
			nx, ny = -nx, -ny
		end
		local segment = {
			ax = a[1],
			ay = a[2],
			bx = b[1],
			by = b[2],
			tx = tx,
			ty = ty,
			nx = nx,
			ny = ny,
			length = length,
			left = min(a[1], b[1]),
			right = max(a[1], b[1]),
			top = min(a[2], b[2]),
			bottom = max(a[2], b[2]),
		}
		left, right = min(left, segment.left), max(right, segment.right)
		for row = floor(segment.top / CELL_SIZE), floor(segment.bottom / CELL_SIZE) do
			for col = floor(segment.left / CELL_SIZE), floor(segment.right / CELL_SIZE) do
				local index = col * self.rows + row + 1
				local cell = self.grid[index]
				if not cell then
					cell = {}
					self.grid[index] = cell
				end
				cell[#cell + 1] = segment
			end
		end
	end
	stroke.left, stroke.right = left, right
end

-- ─────────────────────────────────────
function rider:hit_endpoint(rx, ry, dx, dy, movement2, nx, ny, limit)
	local approach = rx * dx + ry * dy
	local gap = rx * rx + ry * ry - RADIUS * RADIUS
	if approach >= 0 or gap < -2 * RADIUS * CONTACT_GAP then
		return
	end
	local discriminant = approach * approach - movement2 * gap
	if discriminant <= 0 then
		return
	end
	local time = max(0, gap / (-approach + sqrt(discriminant)))
	if time > limit then
		return
	end
	local hx, hy = rx + dx * time, ry + dy * time
	local length = sqrt(hx * hx + hy * hy)
	hx, hy = hx / length, hy / length
	if hx * nx + hy * ny >= -EPS and dx * hx + dy * hy < -EPS then
		return time, hx, hy
	end
end

-- ─────────────────────────────────────
function rider:hit_segment(s, px, py, dx, dy, movement2, limit)
	local rx, ry = px - s.ax, py - s.ay
	local distance = rx * s.nx + ry * s.ny
	local normal_motion = dx * s.nx + dy * s.ny
	local hitx, hity
	if normal_motion < -EPS and distance >= RADIUS - CONTACT_GAP then
		local time = max(0, (RADIUS - distance) / normal_motion)
		local along = (rx + time * dx) * s.tx + (ry + time * dy) * s.ty
		if time <= limit and along >= 0 and along <= s.length then
			limit, hitx, hity = time, s.nx, s.ny
		end
	end

	-- Rounded end caps let the rider roll over convex joints.
	local t, nx, ny = self:hit_endpoint(rx, ry, dx, dy, movement2, s.nx, s.ny, limit)
	if t and (not hitx or t < limit) then
		limit, hitx, hity = t, nx, ny
	end
	t, nx, ny = self:hit_endpoint(px - s.bx, py - s.by, dx, dy, movement2, s.nx, s.ny, limit)
	if t and (not hitx or t < limit) then
		limit, hitx, hity = t, nx, ny
	end
	return limit, hitx, hity
end

-- ─────────────────────────────────────
function rider:collision(px, py, dx, dy)
	local movement2 = dx * dx + dy * dy
	if movement2 <= EPS * EPS then
		return
	end
	local left, right = min(px, px + dx) - RADIUS, max(px, px + dx) + RADIUS
	local top, bottom = min(py, py + dy) - RADIUS, max(py, py + dy) + RADIUS
	local first_col = max(0, floor(left / CELL_SIZE))
	local last_col = floor(min(self.rightmost_view + self.w, right) / CELL_SIZE)
	local first_row, last_row = max(0, floor(top / CELL_SIZE)), min(self.rows - 1, floor(bottom / CELL_SIZE))
	local best, hitx, hity = 1, nil, nil
	for row = first_row, last_row do
		for col = first_col, last_col do
			local cell = self.grid[col * self.rows + row + 1]
			if cell then
				for _, s in ipairs(cell) do
					if s.right >= left and s.left <= right and s.bottom >= top and s.top <= bottom then
						local t, nx, ny = self:hit_segment(s, px, py, dx, dy, movement2, best)
						if nx and (not hitx or t < best) then
							best, hitx, hity = t, nx, ny
						end
					end
				end
			end
		end
	end
	return best, hitx, hity
end

-- ─────────────────────────────────────
function rider:step()
	self.vy = self.vy + self.gravity * DT
	local remaining, contacted = DT, false
	for _ = 1, 6 do
		local dx, dy = self.vx * remaining, self.vy * remaining
		local t, nx, ny = self:collision(self.x, self.y, dx, dy)
		if not nx then
			self.x, self.y = self.x + dx, self.y + dy
			break
		end

		self.x = self.x + dx * t + nx * CONTACT_GAP
		self.y = self.y + dy * t + ny * CONTACT_GAP
		local vn = self.vx * nx + self.vy * ny
		self.vx, self.vy = self.vx - vn * nx, self.vy - vn * ny
		local tx, ty = -ny, nx
		if tx < 0 then
			tx, ty = -tx, -ty
		end
		self.contact_angle = atan2(ty, tx)
		self.contact_nx, self.contact_ny = nx, ny
		contacted = true
		remaining = remaining * (1 - t)
		if remaining < EPS then
			break
		end
	end
	if contacted then
		local damping = 1 - min(1, self.friction * DT)
		self.vx, self.vy = self.vx * damping, self.vy * damping
	end
	self.angle = self.angle + (self.contact_angle - self.angle) * TURN_BLEND
end

-- ─────────────────────────────────────
function rider:report_motion(force)
	-- Allow a small separation before takeoff so track joints don't cause false transitions.
	local distance = self.skiing and RELEASE_PROBE or CONTACT_PROBE
	local dx, dy = -distance * self.contact_nx, -distance * self.contact_ny
	local _, nx = self:collision(self.x, self.y, dx, dy)
	local skiing = nx ~= nil
	if force or skiing ~= self.skiing then
		self.skiing = skiing
		self:outlet(2, "symbol", { skiing and "skiing" or "flying" })
	end
end

-- ─────────────────────────────────────
function rider:tick()
	if not self.running then
		return
	end
	for _ = 1, STEPS do
		self:step()
	end
	if self.x < -40 or self.x > self.rightmost_view + self.w + 40 or self.y > self.h + 40 or self.y < -500 then
		self:pause()
		self.finished = true
	else
		self.clock:delay(FRAME)
	end
	if not self:follow_rider() then
		self:repaint(3)
	end
	local vx, vy = self.vx, self.vy
	local frame = { self.x, self.y, vx, vy, sqrt(vx * vx + vy * vy) }
	self:report_motion()
	-- Pd processes outlet feedback synchronously, which can delete this instance.
	if self.clock then
		self:outlet(1, "list", frame)
	end
end

-- ─────────────────────────────────────
function rider:track_path(stroke, tip)
	local first = stroke[1]
	local path = Path(first[1], first[2])
	if #stroke + (tip and 1 or 0) == 2 then
		-- Pd-Lua's Vanilla graphics backend requires three points for stroke_path.
		local last = tip or stroke[2]
		path:line_to((first[1] + last[1]) / 2, (first[2] + last[2]) / 2)
	end
	for i = 2, #stroke do
		path:line_to(stroke[i][1], stroke[i][2])
	end
	if tip then
		path:line_to(tip[1], tip[2])
	end
	return path
end

-- ─────────────────────────────────────
function rider:draw_visible_track(g, stroke, left, right)
	if stroke.right < left or stroke.left > right then
		return
	end
	if stroke.left >= left and stroke.right <= right then
		stroke.path = stroke.path or self:track_path(stroke)
		g:stroke_path(stroke.path, 2)
		return
	end

	-- Clip each visible section separately so a stroke can leave and re-enter the view.
	local visible = {}
	for i = 2, #stroke do
		local a, b = stroke[i - 1], stroke[i]
		if max(a[1], b[1]) >= left and min(a[1], b[1]) <= right then
			local ax, bx = max(left, min(right, a[1])), max(left, min(right, b[1]))
			local ay, by = a[2], b[2]
			if ax ~= a[1] then
				ay = a[2] + (b[2] - a[2]) * (ax - a[1]) / (b[1] - a[1])
			end
			if bx ~= b[1] then
				by = a[2] + (b[2] - a[2]) * (bx - a[1]) / (b[1] - a[1])
			end
			if #visible == 0 then
				visible[1] = { ax, ay }
			end
			self:append_point(visible, bx, by)
			if bx ~= b[1] then
				if #visible > 1 then
					g:stroke_path(self:track_path(visible), 2)
				end
				visible = {}
			end
		end
	end
	if #visible > 1 then
		g:stroke_path(self:track_path(visible), 2)
	end
end

-- ─────────────────────────────────────
function rider:draw_rider_part(g, points, x, y, tx, ty)
	local first = points[1]
	local path = Path(x + tx * first[1] + ty * first[2], y + ty * first[1] - tx * first[2])
	for i = 2, #points do
		local u, v = points[i][1], points[i][2]
		path:line_to(x + tx * u + ty * v, y + ty * u - tx * v)
	end
	g:stroke_path(path, 2)
end

-- ─────────────────────────────────────
function rider:mouse_down(x, y)
	if self.running or x < 0 or x > self.w or y < 0 or y > self.h then
		return
	end
	x = x + self.view_x
	if self.spawn_mode then
		self:set_spawn(x, y)
	else
		self:finish_stroke()
		local point = { x, y }
		self.stroke = { point, tip = point }
	end
end

-- ─────────────────────────────────────
function rider:mouse_drag(x, y)
	if self.stroke and self:sample_stroke(x, y, 2) then
		self:repaint(2)
	end
end

-- ─────────────────────────────────────
function rider:mouse_up(x, y)
	if self.stroke then
		self:sample_stroke(x, y, EPS)
		self:finish_stroke()
	end
end

-- ─────────────────────────────────────
function rider:paint(g)
	if self.dark then
		g:set_color(30, 32, 35)
	else
		g:set_color(250, 250, 248)
	end
	g:fill_all()
	if self.dark then
		g:set_color(220, 224, 228)
	else
		g:set_color(37, 40, 44)
	end
	g:translate(-self.view_x, 0)
	for _, stroke in ipairs(self.strokes) do
		self:draw_visible_track(g, stroke, self.view_x, self.view_x + self.w)
	end
end

-- ─────────────────────────────────────
function rider:paint_layer_2(g)
	local stroke = self.stroke
	if stroke and stroke.previous then
		if self.dark then
			g:set_color(220, 224, 228)
		else
			g:set_color(37, 40, 44)
		end
		g:translate(-self.view_x, 0)
		g:stroke_path(self:track_path(stroke, stroke.tip), 2)
		g:reset_transform()
	end

	local x, y = self.spawn_x - self.view_x, self.spawn_y
	if x < 0 or x > self.w or y < 0 or y > self.h then
		-- Keep a canvas item for Pd's layer ordering when the marker is out of view.
		g:set_color(0, 0, 0, 0)
		g:fill_rect(0, 0, 1, 1)
		return
	end
	g:set_color(45, 120, 205)
	if self.spawn_mode then
		g:fill_ellipse(x - 5, y - 5, 10, 10)
	else
		g:stroke_ellipse(x - 5, y - 5, 10, 10, 1)
	end
	g:draw_line(x - 8, y, x + 8, y)
	g:draw_line(x, y - 8, x, y + 8)
end

-- ─────────────────────────────────────
function rider:paint_layer_3(g)
	local x, y = self.x - self.view_x, self.y
	if x < 0 or x > self.w or y < 0 or y > self.h then
		return
	end
	local tx, ty = math.cos(self.angle), math.sin(self.angle)
	g:set_color(190, 44, 45)
	for _, points in ipairs(SKIS) do
		self:draw_rider_part(g, points, x, y, tx, ty)
	end
	if self.dark then
		g:set_color(245, 245, 245)
	else
		g:set_color(25, 28, 32)
	end
	for _, points in ipairs(FIGURE) do
		self:draw_rider_part(g, points, x, y, tx, ty)
	end
	g:fill_ellipse(x + 21 * ty - 4, y - 21 * tx - 4, 8, 8)
end
