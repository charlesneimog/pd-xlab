local b_partials = pd.Class:new():register("x.dddd2loris")
local bhack = require("bhack")

-- ─────────────────────────────────────
function b_partials:initialize(name, args)
	self.inlets = 1
	self.outlets = 1

	return true
end

-- ─────────────────────────────────────
function b_partials:in_1_dddd(atoms)
	local dddd = bhack.dddd:new_from_atoms(self, atoms)
	if not dddd then
		return
	end
	local partials = dddd:get_table()
	self:outlet(1, "begin", {})
	for _, partial in ipairs(partials) do
		self:outlet(1, "partial", { partial.label or 0 })
		local points = {}
		for _, bp in ipairs(partial.breakpoints) do
			points[#points + 1] = bp.time
			points[#points + 1] = bp.frequency
			points[#points + 1] = bp.amplitude
			points[#points + 1] = bp.phase
			points[#points + 1] = bp.bandwidth
		end

		if #points > 0 then
			self:outlet(1, "points", points)
		end
	end

	self:outlet(1, "finish", {})
end

-- ─────────────────────────────────────
function b_partials:in_1_reload()
	self:dofilex(self._scriptname)
	self:initialize()
end
