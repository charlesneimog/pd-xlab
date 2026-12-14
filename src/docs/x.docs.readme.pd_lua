local readme = pd.Class:new():register("x.docs.readme")
local theme = require("xlab_theme")
local horizontal_padding = 12

-- ─────────────────────────────────────
function readme:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	args = args or {}
	self.width = math.max(240, math.floor(tonumber(args[1]) or 740))
	self.lines = {}
	self.y = 10

	self:add_text("xlab", 26, "accent", 2)
	self:add_text("Experimental Computer Music Library for Pure Data", 14, "foreground", 2)
	self:add_text("Object reference - Charles K. Neimog", 11, "muted", 10)

	self:add_text(
		"An experimental collection of Pure Data externals and abstractions for computer music research, algorithmic composition, sound synthesis, real-time audio processing, and musical interaction.",
		11, "foreground", 10
	)

	self:add_text("Always add [declare -lib xlab] to your patch.", 11, "accent", 2)
	self:add_text("Open a category and right-click an object to access its help patch.", 10, "foreground", 2)
	self:add_text("Objects unavailable in this build are listed as comments.", 10, "muted", 10)

	self:add_text("Suggested citation", 11, "accent", 2)
	self:add_text("Neimog, Charles K. xlab: Experimental Computer Music Library for Pure Data.", 10, "foreground", 2)
	self:add_text("https://github.com/charlesneimog/pd-xlab", 10, "accent", 0)

	self:set_size(self.width, self.y + 10)
	return true
end

-- ─────────────────────────────────────
function readme:add_line(text, size, color)
	self.lines[#self.lines + 1] = {
		text = text,
		size = size,
		color = color,
		y = self.y,
	}
	self.y = self.y + size + 4
end

-- ─────────────────────────────────────
function readme:add_text(text, size, color, gap)
	local limit = math.max(1, math.floor((self.width - 2 * horizontal_padding) / (size * 0.68)))
	local line = ""

	for token in text:gmatch("%S+") do
		local word = token

		while #word > limit do
			if line ~= "" then
				self:add_line(line, size, color)
				line = ""
			end

			self:add_line(word:sub(1, limit), size, color)
			word = word:sub(limit + 1)
		end

		if word ~= "" then
			if line ~= "" and #line + #word + 1 > limit then
				self:add_line(line, size, color)
				line = word
			else
				line = line == "" and word or line .. " " .. word
			end
		end
	end

	if line ~= "" then
		self:add_line(line, size, color)
	end

	self.y = self.y + gap
end

-- ─────────────────────────────────────
function readme:paint(g)
	local w, h = self:get_size()
	local text_width = w - 2 * horizontal_padding
	local background = pd.bg_color()
	local foreground = pd.fg_color()
	local colors = {
		foreground = foreground,
		accent = pd.sel_color(),
		muted = { theme.mix(background, foreground, 0.75) },
	}

	g:set_color(table.unpack(background))
	g:fill_rect(0, 0, w, h)

	for _, line in ipairs(self.lines) do
		g:set_color(table.unpack(colors[line.color]))
		g:draw_text(line.text, horizontal_padding, line.y, text_width, line.size)
	end

	g:set_color(table.unpack(colors.accent))
	g:fill_rect(0, 0, w, 2)
	g:fill_rect(0, h - 2, w, 2)
end
