local b_partials = pd.Class:new():register("x.dddd2loris")
local bhack = require("bhack")
local stream = require("xlab_loris_stream")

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
	local ok, dddd = pcall(bhack.dddd.new_from_atoms, bhack.dddd, self, atoms)
	local data = ok and dddd and dddd:get_table()
	local partials = type(data) == "table" and (data.partials or data)
	if type(partials) == "table" and type(partials.breakpoints) == "table" then
		partials = { partials }
	elseif type(partials) ~= "table" or (#partials == 0 and next(partials) ~= nil) then
		return self:error("[x.dddd2loris] Expected a dddd partial or PartialList")
	end

	stream.send(self, 1, partials, data._playback)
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
