local diamond = pd.Class:new():register("x.ji.diamond-draw")

-- ─────────────────────────────────────
function diamond:initialize(name, args)
	self.inlets = 1
	self.outlets = 1
	self:set_size(200, 200)

	self.background = pd.bg_color()
	self.foreground = pd.fg_color()

	local limit
	if #args == 0 then
		limit = 5
	else
		limit = args[1]
	end

	self.identities = {}
	local count = 0
	while true do
		if count % 2 ~= 0 then
			table.insert(self.identities, count)
			if count == limit then
				break
			end
		end
		count = count + 1
	end

	self.N = #self.identities
	self.fundamental = 440
	self.isdown = false

	return true
end

-- ─────────────────────────────────────
function diamond:in_1_fund(atoms)
	self.fundamental = atoms[1]
end

-- ─────────────────────────────────────
function diamond:in_1_limit(atoms)
	local limit = atoms[1]
	self.identities = {}
	local count = 0
	while true do
		if count % 2 ~= 0 then
			table.insert(self.identities, count)
			if count == limit then
				break
			end
		end
		count = count + 1
	end
	self.N = #self.identities
	self:repaint()
end

-- ─────────────────────────────────────
function diamond:point_in_poly(px, py, poly)
	local inside = false
	local j = #poly
	for i = 1, #poly do
		local xi, yi = poly[i][1], poly[i][2]
		local xj, yj = poly[j][1], poly[j][2]

		if ((yi > py) ~= (yj > py)) and (px < (xj - xi) * (py - yi) / (yj - yi + 0.000001) + xi) then
			inside = not inside
		end
		j = i
	end
	return inside
end

-- ─────────────────────────────────────
function diamond:mouse_move(x, y)
	for _, cell in ipairs(self.cells) do
		if self:point_in_poly(x, y, cell.poly) then
			self.over = cell
			self:repaint(2)
			return
		end
	end
	self.over = nil
	self:repaint(2)
end

-- ─────────────────────────────────────
function diamond:mouse_down(x, y)
	local hz = self.over.fraction[1] / self.over.fraction[2] * self.fundamental
	self.midi = 69 + 12 * (math.log(hz / 440) / math.log(2))
	self:outlet(1, "list", { self.midi, 60 })
end

-- ─────────────────────────────────────
local function rotate_point(x, y, angle)
	local c = math.cos(angle)
	local s = math.sin(angle)
	return x * c - y * s, x * s + y * c
end

-- ─────────────────────────────────────
function diamond:paint(g)
	local w, h = self:get_size()
	local size = math.min(w, h)
	local padding = 6
	local big = (size - padding * 2) / math.sqrt(2)

	local cx, cy = w / 2, h / 2
	local angle = math.rad(45)
	local cell = big / self.N
	local half = big / 2
	local font_size = 8

	g:set_color(table.unpack(self.background))
	g:fill_all()

	self.cells = {}

	for i = 1, self.N do
		local otonal = self.identities[i]

		for j = 1, self.N do
			local utonal = self.identities[j]
			local fraction = otonal .. "/" .. utonal

			local x = -half + (i - 1) * cell
			local y = -half + (j - 1) * cell

			local x1, y1 = rotate_point(x, y, angle)
			local x2, y2 = rotate_point(x + cell, y, angle)
			local x3, y3 = rotate_point(x + cell, y + cell, angle)
			local x4, y4 = rotate_point(x, y + cell, angle)

			local p = Path(cx + x1, cy + y1)
			p:line_to(cx + x2, cy + y2)
			p:line_to(cx + x3, cy + y3)
			p:line_to(cx + x4, cy + y4)
			p:close()

			g:set_color(table.unpack(self.foreground))
			g:stroke_path(p, 1)

			-- Cell center
			local tx, ty = rotate_point(x + cell / 2, y + cell / 2, angle)

			-- Text dimensions
			local text_width = #fraction * font_size * 0.6
			local text_height = font_size * 1.2

			-- Centered text position
			local text_x = cx + tx - text_width / 2
			local text_y = cy + ty - text_height / 2

			g:draw_text(fraction, text_x, text_y, text_width + 4, font_size)

			table.insert(self.cells, {
				poly = {
					{ cx + x1, cy + y1 },
					{ cx + x2, cy + y2 },
					{ cx + x3, cy + y3 },
					{ cx + x4, cy + y4 },
				},
				fraction = { otonal, utonal },
				fraction_str = fraction,
				text_pos = { text_x, text_y },
			})
		end
	end
end

-- ─────────────────────────────────────
function diamond:paint_layer_2(g)
	if not self.over then
		return
	end

	-- Adaptive hover color
	local mix = 0.20
	local hover = {}
	for i = 1, 3 do
		hover[i] = math.floor(self.background[i] * (1 - mix) + self.foreground[i] * mix)
	end

	local poly = self.over.poly
	local p = Path(poly[1][1], poly[1][2])
	for i = 2, #poly do
		p:line_to(poly[i][1], poly[i][2])
	end

	p:close()
	g:set_color(table.unpack(hover))
	g:fill_path(p)
	g:set_color(table.unpack(self.foreground))
	g:stroke_path(p, 1)
	g:draw_text(self.over.fraction_str, self.over.text_pos[1], self.over.text_pos[2], 40, 8)
end

-- ─────────────────────────────────────
function diamond:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize("diamond", { 5 })
	--self:repaint()
end
