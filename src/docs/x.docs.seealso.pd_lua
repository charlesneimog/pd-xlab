local seealso = pd.Class:new():register("x.docs.seealso")
local doc = require("xlab_doc")
local theme = require("xlab_theme")

-- ─────────────────────────────────────
function seealso:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	self.name = args[1]
	self.object = doc.load(self, self.name)
	self.buttons = {}

	self.items = {}
	if self.object then
		for _, name in ipairs(self.object.seealso or {}) do
			if name ~= self.name then
				table.insert(self.items, name)
			end
		end
	end

	if #self.items > 4 then
		for i = #self.items, 2, -1 do
			local j = math.random(i)
			self.items[i], self.items[j] = self.items[j], self.items[i]
		end

		while #self.items > 4 do
			table.remove(self.items)
		end
	end

	local x = 49
	for _, name in ipairs(self.items) do
		local width = #name * 5.2 + 10
		table.insert(self.buttons, {
			name = name,
			x = x,
			w = width,
		})
		x = x + width
	end

	self:set_size(math.ceil(x), 14)
	return true
end

-- ─────────────────────────────────────
function seealso:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize(nil, self:get_args())
	self:repaint()
end

-- ─────────────────────────────────────
function seealso:mouse_down(x, y)
	for _, button in ipairs(self.buttons) do
		if x >= button.x and x <= button.x + button.w then
			pd.send("pd", "open", {
				button.name .. "-help.pd",
				pd._canvaspath(self._object),
			})
			return
		end
	end
end

-- ─────────────────────────────────────
function seealso:paint(g)
	local w, h = self:get_size()
	local background = pd.bg_color()
	local foreground = pd.fg_color()

	g:set_color(table.unpack(background))
	g:fill_rect(0, 0, w, h)

	g:set_color(theme.mix(background, foreground, 0.75))
	g:draw_text("See also:", 2, 2, 45, 8)

	g:set_color(table.unpack(foreground))

	for _, button in ipairs(self.buttons) do
		local x = button.x
		local bw = button.w - 4

		g:stroke_rect(x, 1, bw, 12, 0.1)
		g:fill_rect(x, 1, 5, 2)
		g:draw_text(button.name, x + 3, 2, bw - 6, 8)
	end
end
