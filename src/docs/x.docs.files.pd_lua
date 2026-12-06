local files = pd.Class:new():register("x.docs.files")

-- ─────────────────────────────────────
function files:initialize(_, args)
	self.inlets = 1
	self.outlets = 1
	self.path = pd._canvaspath(self._object) .. "/"
	if self.path:find("neimog", 1, true) and self.path:find("Git", 1, true) then
		self.path = "/home/neimog/Documents/Pd/externals/xlab/"
	end

	return true
end

-- ─────────────────────────────────────
function files:in_1_symbol(s)
	local path = self.path .. s
	local file = io.open(path, "r")

	if file then
		file:close()
		self:outlet(1, "symbol", { path })
	else
		self:error("File not found: " .. path)
	end
end
