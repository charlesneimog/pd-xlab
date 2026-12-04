local musicxml = require("score/import-export/musicxml")
local dddd = require("dddd")
local output_parts = require("score/compatibility/pd_voice_output")
local importer = pd.Class:new():register("x.musicxml")

-- ─────────────────────────────────────
function importer:initialize(_, args)
	self.inlets = 1
	self.outlets = 1
	self.path = args and args[1]
	self.material = nil
	return true
end

-- ─────────────────────────────────────
function importer:in_1_getdata()
	if not self.material then
		self:error("[x.musicxml] read a MusicXML file before requesting its data")
		return
	end
	output_parts(self, self.material)
end

-- ─────────────────────────────────────
function importer:in_1_read(atoms)
	local path = atoms and atoms[1]
	if type(path) ~= "string" or path == "" or #atoms ~= 1 then
		self:error("[x.musicxml] read expects a MusicXML file path")
		return
	end

	local full_path = path

	if not path:match("^[/\\]") and not path:match("^%a:[/\\]") then
		local directories = {
			pd._canvaspath(self._object) or "",
			self._loadpath or "",
		}

		for _, directory in ipairs(directories) do
			if directory ~= "" then
				local candidate = directory:gsub("[/\\]+$", "") .. "/" .. path
				local file = io.open(candidate, "rb")
				if file then
					file:close()
					full_path = candidate
					break
				end
			end
		end
	end

	local ok, material = pcall(musicxml.import_voice, full_path)
	if not ok then
		self:error("[x.musicxml] " .. material)
		return
	end

	self.path, self.material = path, material
	local voice = dddd:new_from_table(self, material)
	voice:set_type("voice")
	voice:output(1)
end

-- ─────────────────────────────────────
function importer:in_1_symbol(path)
	self:in_1_read({ path })
end

-- ─────────────────────────────────────
function importer:in_1_bang()
	self:in_1_read({ self.path })
end
