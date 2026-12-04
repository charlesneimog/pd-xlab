local status = pd.Class:new():register("x.docs.status")
local doc = require("xlab_doc")

local states = {
	prototype = { "Prototype", 100, 116, 139 },
	experimental = { "Experimental", 124, 58, 237 },
	stable = { "Stable", 21, 128, 61 },
	deprecated = { "Deprecated", 185, 28, 28 },
	incomplete = { "Incomplete", 180, 83, 9 },
	ai_generated = { "Vibe Coded", 8, 145, 178 },
}

-- ─────────────────────────────────────
function status:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	args = args or {}
	local name = tostring(args[1] or "experimental")
	self.state = states[name:lower()]

	if not self.state then
		local data = doc.load(self, name)

		if not data then
			return false
		end

		self.state = states[tostring(data.status or ""):lower()]

		if not self.state then
			self:error("[x.gui.status] Invalid or missing status: " .. name)
			return false
		end
	end

	local h = 10
	local font_size = h - 2
	local w = math.ceil(#self.state[1] * font_size * 0.68) + 4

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
