local status = pd.Class:new():register("x.gui.status")

local states = {
	prototype = { "Prototype", 100, 110, 125 },
	experimental = { "Experimental", 173, 112, 20 },
	stable = { "Stable", 35, 130, 75 },
	deprecated = { "Deprecated", 175, 55, 55 },
}

-- ─────────────────────────────────────
function status:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	local name = tostring(args and args[1] or "experimental"):lower()
	self.state = states[name]

	if not self.state then
		self:error("[x.gui.status] Invalid status: " .. name)
		return false
	end

	local h = 10
	local font_size = h - 2
	local w = math.ceil(#self.state[1] * font_size * 0.65) + 4

	pd.post(pd.flavor())

	self:set_size(w, h)
	return true
end

-- ─────────────────────────────────────
function status:paint(g)
	local w, h = self:get_size()
	local s = self.state

	g:set_color(0, 0, 0)
	g:fill_all()

	g:set_color(s[2], s[3], s[4])
	g:fill_rect(0, 0, w, h)

	g:set_color(255, 255, 255)
	g:draw_text(s[1], 2, 1, w - 4, h - 2)
end
