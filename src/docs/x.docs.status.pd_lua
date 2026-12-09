local status = pd.Class:new():register("x.docs.status")
local doc = require("xlab_doc")
local theme = require("xlab_theme")

local states = {
	prototype = { "Prototype", pd.fg_color, 0.18 },
	experimental = { "Experimental", pd.sel_color, 0.28 },
	stable = { "Stable", pd.sel_color, 0.12 },
	deprecated = { "Deprecated", pd.gop_color, 0.30 },
	incomplete = { "Incomplete", pd.gop_color, 0.16 },
	ai_generated = { "Vibe Coded", pd.fg_color, 0.08 },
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

	g:set_color(theme.mix(pd.bg_color(), s[2](), s[3]))
	g:fill_rect(0, 0, w, h)

	g:set_color(table.unpack(pd.fg_color()))
	g:draw_text(s[1], 2, 1, w - 4, h - 2)
end
