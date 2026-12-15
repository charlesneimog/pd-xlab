local xguistep = pd.Class:new():register("x.docs.step")

-- ─────────────────────────────────────
function xguistep:initialize(_, args)
	pd.post("correct")
	self.inlets = 0
	self.outlets = 0
	self.args = args

	self.font = args[2] or 10
	self.text = string.format("%.0f", args[1] or 1)

	self.text_width = #self.text * self.font * 0.6
	self.diameter = math.ceil(math.max(self.font * 1.4, self.text_width + 2))

	self.size = self.diameter + 2
	self:set_size(self.size, self.size)

	return true
end

-- ─────────────────────────────────────
function xguistep:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize("x.docs.step", self.args)
	self:postinitialize()
end

-- ─────────────────────────────────────
function xguistep:paint(g)
	local center = self.size / 2

	g:set_color(table.unpack(pd.gop_color()))
	g:stroke_ellipse(1, 1, self.size - 2, self.size - 2, 1)

	g:draw_text(self.text, center, center, self.size, self.font, 4)
end
