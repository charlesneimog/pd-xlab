local b_partials = pd.Class:new():register("x.dddd2loris")
local bhack = require("bhack")

local PLAYBACK_MESSAGES = {
	play = true,
	pause = true,
	stop = true,
	seek = true,
	speed = true,
	clear = true,
	_play_selection = true,
}

-- ─────────────────────────────────────
function b_partials:initialize()
	self.inlets = 1
	self.outlets = 1

	return true
end

-- ─────────────────────────────────────
function b_partials:in_1_dddd(atoms)
	local original = _G.dddd_outlets[atoms[1]]
	local playback = type(original) == "table" and original._loris
	if playback and (playback.cursor or (playback.data_only and playback.editor == self.playback_editor)) then
		return
	end

	local ok, dddd = pcall(bhack.dddd.new_from_atoms, bhack.dddd, self, atoms)
	local data = ok and dddd and dddd:get_table()
	local partials = type(data) == "table" and (data.partials or data)
	if type(partials) ~= "table" or (#partials == 0 and next(partials) ~= nil) then
		return self:error("[x.dddd2loris] Expected a dddd PartialList")
	end

	local settings = playback and playback.settings
	self:set_playback_editor(settings and playback.editor or nil)
	self:stream(partials, settings or data._playback)
end

-- ─────────────────────────────────────
function b_partials:in_1(selector, atoms)
	if PLAYBACK_MESSAGES[selector] then
		self:outlet(1, selector, atoms)
	end
end

-- ─────────────────────────────────────
function b_partials:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize()
end

-- ─────────────────────────────────────
function b_partials:set_playback_editor(editor)
	if self.playback_editor then
		self.playback_editor.playback_bridges[self] = nil
	end
	self.playback_editor = editor
	if editor then
		editor.playback_bridges[self] = true
	end
end

-- ─────────────────────────────────────
function b_partials:finalize()
	self:set_playback_editor(nil)
end

-- ─────────────────────────────────────
function b_partials:stream(partials, settings)
	self:outlet(1, "begin", {})
	if type(settings) == "table" then
		self:outlet(1, "_prepare", settings)
	end
	for _, partial in ipairs(partials) do
		self:outlet(1, "partial", { partial.label or 0 })
		local points = {}
		for _, bp in ipairs(partial.breakpoints) do
			points[#points + 1] = bp.time
			points[#points + 1] = bp.frequency
			points[#points + 1] = bp.amplitude
			points[#points + 1] = bp.phase or 0
			points[#points + 1] = bp.bandwidth or 0
		end

		if #points > 0 then
			self:outlet(1, "points", points)
		end
	end

	self:outlet(1, "finish", {})
end
