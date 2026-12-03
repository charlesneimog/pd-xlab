local header = pd.Class:new():register("x.docs.header")
local doc = require("xlab_doc")

-- ─────────────────────────────────────
function header:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	args = args or {}
	local first = 1
	local width = 420

	if type(args[1]) == "number" then
		width = args[1]
		first = 2
	end

	self.title = tostring(args[first] or "Object reference")
	self.notice = "Always add 'declare -lib xlab' to your patch."
	self.author = "Charles K. Neimog"

	local description = {}
	for i = first + 1, #args do
		description[#description + 1] = tostring(args[i])
	end
	self.description = table.concat(description, " ")
	if self.description == "" and type(args[first]) == "string" then
		local data = doc.load(self, args[first], true)
		self.description = data and data.description or ""
	end

	self.author_width = math.ceil(#self.author * 8 * 0.65)

	local title_width = #self.title * 18 * 0.65 + 80
	local desc_width = #self.description * 11 * 0.65 + 20
	local footer_width = #self.notice * 9 * 0.65 + self.author_width + 30

	local w = math.ceil(math.max(width, title_width, desc_width, footer_width))
	local h = self.description == "" and 45 or 61

	self:set_size(w, h)
	return true
end

-- ─────────────────────────────────────
function header:paint(g)
	local w, h = self:get_size()

	g:set_color(255, 255, 255)
	g:fill_rect(0, 0, w, h)

	g:set_color(0, 0, 0)
	g:draw_text(self.title, 10, 4, w - 70, 18)

	if self.description ~= "" then
		g:draw_text(self.description, 10, 27, w - 20, 11)
	end

	g:set_color(101, 79, 240)
	g:draw_text("xlab", w - 42, 6, 34, 13)
	g:draw_text(self.notice, 10, h - 15, w - self.author_width - 30, 9)
	g:fill_rect(0, h - 2, w, 2)

	g:set_color(85, 85, 85)
	g:draw_text(self.author, w - self.author_width, h - 15, self.author_width, 9)
end
