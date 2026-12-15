local loris = pd.Class:new():register("x.loris.partials")
local bhack = require("bhack")
local theme = require("xlab_theme")

local AMP_LEVELS = 32
local DEFAULT_RANGE_DB = 70
local DEFAULT_WIDTH, DEFAULT_HEIGHT = 600, 300
local MIN_WIDTH, MIN_HEIGHT = 150, 100
local TWO_PI = 2 * math.pi
local HIT_RADIUS = 6

-- ─────────────────────────────────────
local CHOICES = {
	frequency_scale = { { "linear", "Linear" }, { "log", "Logarithmic" } },
	dots = { { "auto", "Auto" }, { 1, "On" }, { 0, "Off" } },
	amp_reference = { { "source", "Source peak" }, { "auto", "Current peak" }, { "fixed", "Fixed" } },
	mode = {
		{ "rect", "Rectangle" },
		{ "partial", "Partial" },
		{ "point", "Point" },
		{ "lasso", "Lasso" },
		{ "time", "Time range" },
		{ "frequency", "Frequency range" },
		{ "move", "Move" },
		{ "frequency_shift", "Frequency shift" },
		{ "time_shift", "Time shift" },
		{ "transpose", "Transpose" },
		{ "stretch", "Stretch" },
		{ "amplitude", "Amplitude" },
		{ "pan", "Pan" },
		{ "draw", "Draw" },
		{ "scrub", "Scrub" },
	},
	rect_scope = { { "points", "Points" }, { "partials", "Whole partials" } },
	selection_mode = { { "replace", "Replace" }, { "add", "Add" }, { "subtract", "Subtract" }, { "toggle", "Toggle" } },
	edit_output = { { "all", "Full analysis" }, { "selection", "Selection" }, { "none", "Off" } },
	phase_mode = { { "recompute", "Recompute" }, { "keep", "Keep" } },
}

-- ─────────────────────────────────────
local PROPERTY_MESSAGES = {
	contrast = true,
	cursor_output = true,
	draw_amplitude = true,
	draw_bandwidth = true,
	draw_velocity = true,
	history_limit = true,
	range_db = true,
	reference_db = true,
	selection_color = true,
	status = true,
}

-- ─────────────────────────────────────
local SELECTION_MODES = {
	rect = true,
	partial = true,
	point = true,
	lasso = true,
	time = true,
	frequency = true,
}

-- ─────────────────────────────────────
local EDIT_MODES = {
	move = true,
	frequency_shift = true,
	time_shift = true,
	transpose = true,
	stretch = true,
	amplitude = true,
}

-- ─────────────────────────────────────
local NOTE_NAMES = {
	"C",
	"C#",
	"D",
	"D#",
	"E",
	"F",
	"F#",
	"G",
	"G#",
	"A",
	"A#",
	"B",
}

-- ─────────────────────────────────────
function loris:initialize(_, args)
	args = args or {}
	self.inlets = 1
	self.outlets = 1
	self.range_db = DEFAULT_RANGE_DB
	self.contrast = 1.3
	self.reference_mode = "source"
	self.fixed_amplitude = 1
	self.selection_color = { 40, 111, 230 }
	self.axis = "linear"
	self.dot_mode = "auto"
	self.mode = "rect"
	self.selection_mode = "replace"
	self.rect_scope = "points"
	self.history_limit = 32
	self.phase_mode = "recompute"
	self.edit_output = "all"
	self.cursor_output = false
	self.status = true
	self.draw_amplitude_db = -20
	self.draw_bandwidth = 0
	self.draw_velocity = false
	self.speed = 1
	self.playback_bridges = self.playback_bridges or {}
	self:reset_analysis()
	self:set_size(
		math.max(tonumber(args[1]) or DEFAULT_WIDTH, MIN_WIDTH),
		math.max(tonumber(args[2]) or DEFAULT_HEIGHT, MIN_HEIGHT)
	)
	-- Properties are saved as flag/value pairs after the plot dimensions.
	for i = 3, #args - 1 do
		local flag = args[i]
		if type(flag) == "string" and flag:sub(1, 1) == "-" then
			local name = flag:sub(2)
			if CHOICES[name] or PROPERTY_MESSAGES[name] then
				self["in_1_" .. name](self, { args[i + 1] })
			end
		end
	end

	if not self.playback_receiver then
		loris.receive_count = (loris.receive_count or 0) + 1
		local address = tostring(self._object):gsub("%s", "")
		self.playback_address = "_x.loris.partials." .. address .. "." .. loris.receive_count
		self.playback_receiver = pd.Receive:new():register(self, self.playback_address, "receive_playback")
		self.playback_revision = 0
	end

	-- pd.post(string.format("BG RGB: %d, %d, %d", table.unpack(pd.bg_color())))
	-- pd.post(string.format("FG RGB: %d, %d, %d", table.unpack(pd.fg_color())))
	-- pd.post(string.format("SE RGB: %d, %d, %d", table.unpack(pd.sel_color())))
	-- pd.post(string.format("GOP RGB: %d, %d, %d", table.unpack(pd.gop_color())))

	return true
end

-- ╭─────────────────────────────────────╮
-- │        Data and undo history        │
-- ╰─────────────────────────────────────╯
-- ─────────────────────────────────────
function loris:in_1_begin()
	self:reset_analysis()
	self.receiving = true
	if self.playback_revision ~= 0 then
		self:next_playback_revision()
		self:send_playback("clear", {})
	end
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_clear()
	local before = self:snapshot()
	if #self.partials == 0 then
		return
	end
	self:commit({}, {}, before, true)
end

-- ─────────────────────────────────────
function loris:in_1_partial(atoms)
	-- A stream cannot append into a list retained by undo history.
	if self.current == false then
		self.current = nil
	end
	if #self.undo_stack > 0 or #self.redo_stack > 0 then
		self.partials = self:shallow(self.partials)
		self.undo_stack, self.redo_stack = {}, {}
	end
	local track = { label = atoms[1], breakpoints = {} }
	self.partials[#self.partials + 1] = track
	self.current = track
end

-- ─────────────────────────────────────
function loris:in_1_points(atoms)
	if self.current == false then
		return
	end
	if not self.current then
		return self:fail("No active partial")
	end
	if #atoms % 5 ~= 0 then
		return self:fail("Invalid breakpoint data")
	end
	local points = self.current.breakpoints
	local last = #points > 0 and points[#points].time or -math.huge
	local pending = {}
	for i = 1, #atoms, 5 do
		local p = {
			time = atoms[i],
			frequency = atoms[i + 1],
			amplitude = atoms[i + 2],
			phase = atoms[i + 3],
			bandwidth = atoms[i + 4],
		}
		if not self:valid_point(p) or p.time <= last then
			return self:fail("Invalid or unordered breakpoint")
		end
		pending[#pending + 1], last = p, p.time
	end
	for _, p in ipairs(pending) do
		points[#points + 1] = p
	end
end

-- ─────────────────────────────────────
function loris:in_1_dddd(atoms)
	local ok, dddd = pcall(bhack.dddd.new_from_atoms, bhack.dddd, self, atoms)
	if not ok or not dddd then
		return self:fail("Invalid dddd")
	end
	return self:load_analysis(dddd:get_table())
end

-- ─────────────────────────────────────
function loris:in_1_finish()
	self.receiving = false
	self.current = nil
	self:recalculate_bounds()
	self.source_amplitude = self.max_amplitude
	self:repaint()
	self:in_1_prepare()
end

-- ─────────────────────────────────────
function loris:in_1_save(atoms)
	local path = self:analysis_path(atoms, "save")
	if path then
		local ok, message = bhack.dddd.save(path, {
			partials = self.partials,
			transport = { speed = self.speed, playhead = self.playhead },
		})
		if not ok then
			return self:fail(message)
		end
	end
end

-- ─────────────────────────────────────
function loris:in_1_load(atoms)
	local path = self:analysis_path(atoms, "load")
	if path then
		local data, message = bhack.dddd.load(path)
		if data == nil then
			return self:fail(message)
		end
		return self:load_analysis(data)
	end
end

-- ─────────────────────────────────────
function loris:in_1_output()
	if self.receiving or self.current then
		self:emit_tracks(self.partials, { editor = self, data_only = true })
	else
		self:in_1_prepare()
	end
end

-- ─────────────────────────────────────
function loris:in_1_bang()
	return self:in_1_output()
end

-- ─────────────────────────────────────
function loris:in_1_output_selected()
	return self:output_selected()
end

-- ─────────────────────────────────────
function loris:in_1_undo()
	if self.drag then
		self:in_1_cancel()
	end
	if #self.undo_stack == 0 then
		return
	end
	self:push_history(self.redo_stack, self:snapshot())
	self:restore(table.remove(self.undo_stack))
	self:after_edit()
end

-- ─────────────────────────────────────
function loris:in_1_redo()
	if self.drag then
		self:in_1_cancel()
	end
	if #self.redo_stack == 0 then
		return
	end
	self:push_history(self.undo_stack, self:snapshot())
	self:restore(table.remove(self.redo_stack))
	self:after_edit()
end

-- ─────────────────────────────────────
function loris:in_1_history_limit(atoms)
	local n = atoms[1]
	if #atoms ~= 1 or not self:finite(n) or n < 0 or n > 200 or n % 1 ~= 0 then
		return self:fail("history_limit expects an integer 0..200")
	end
	self.history_limit = n
	for _, stack in ipairs({ self.undo_stack, self.redo_stack }) do
		while #stack > n do
			table.remove(stack, 1)
		end
	end
end

-- ╭─────────────────────────────────────╮
-- │          Selection messages         │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_select_all()
	local out = {}
	for i, track in ipairs(self.partials) do
		out[i] = self:full_ranges(track)
	end
	self:set_selection(out, "replace")
end

-- ─────────────────────────────────────
function loris:in_1_deselect()
	self:set_selection({}, "replace")
end

-- ─────────────────────────────────────
function loris:in_1_select_none()
	return self:in_1_deselect()
end

-- ─────────────────────────────────────
function loris:in_1_select_invert()
	local out = {}
	for i, track in ipairs(self.partials) do
		local mask = self:range_mask(self.selected[i])
		for j = 1, #track.breakpoints do
			mask[j] = not mask[j] or nil
		end
		out[i] = self:ranges_from_mask(mask, #track.breakpoints)
	end
	self:set_selection(out, "replace")
end

-- ─────────────────────────────────────
function loris:in_1_select_smaller_then(atoms)
	local v = self:number(atoms, "select_smaller_then")
	if v then
		self:select_tracks(function(_, b)
			return b.max_time - b.min_time < v
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_greater_then(atoms)
	local v = self:number(atoms, "select_greater_then")
	if v then
		self:select_tracks(function(_, b)
			return b.max_time - b.min_time > v
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_duration_below(atoms)
	return self:in_1_select_smaller_then(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_select_duration_above(atoms)
	return self:in_1_select_greater_then(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_select_smaller_than(atoms)
	return self:in_1_select_smaller_then(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_select_greater_than(atoms)
	return self:in_1_select_greater_then(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_select_above(atoms)
	local v = self:number(atoms, "select_above")
	if v then
		self:select_tracks(function(_, b)
			return b.min_frequency > v
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_below(atoms)
	local v = self:number(atoms, "select_below")
	if v then
		self:select_tracks(function(_, b)
			return b.max_frequency < v
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_between(atoms)
	if self.current then
		return self:fail("Finish receiving partials before selecting by frequency")
	end
	local selection = self:partials_between(atoms, "select_between")
	if selection then
		self:set_selection(selection)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_time(atoms)
	local a, b = self:interval(atoms, "select_time")
	if a then
		self:set_selection(self:select_points(function(p)
			return p.time >= a and p.time <= b
		end))
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_frequency(atoms)
	local a, b = self:interval(atoms, "select_frequency")
	if a then
		self:set_selection(self:select_points(function(p)
			return p.frequency >= a and p.frequency <= b
		end))
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_formant(atoms)
	local a, b = self:interval(atoms, "select_formant")
	if a then
		self:select_tracks(function(_, t)
			return t.max_frequency >= a and t.min_frequency <= b
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_duration(atoms)
	local a, b = self:interval(atoms, "select_duration")
	if a then
		self:select_tracks(function(_, t)
			local d = t.max_time - t.min_time
			return d >= a and d <= b
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_amplitude_below(atoms)
	local v = self:number(atoms, "select_amplitude_below")
	if v then
		self:select_tracks(function(t)
			return self:rms_db(t) < v
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_amplitude_above(atoms)
	local v = self:number(atoms, "select_amplitude_above")
	if v then
		self:select_tracks(function(t)
			return self:rms_db(t) > v
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_bandwidth_above(atoms)
	local v = self:number(atoms, "select_bandwidth_above")
	if v and v >= 0 and v <= 1 then
		self:select_tracks(function(t)
			return self:average(t, function(p)
				return p.bandwidth or 0
			end) > v
		end)
	elseif v then
		self:fail("Bandwidth threshold must be 0..1")
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_energy_top(atoms)
	local n = self:number(atoms, "select_energy_top")
	if not n then
		return
	end
	if n < 0 or n % 1 ~= 0 then
		return self:fail("Expected a nonnegative integer")
	end
	local ranking = {}
	for i, track in ipairs(self.partials) do
		if #track.breakpoints > 0 then
			local energy = self:track_energy(track)
			ranking[#ranking + 1] = { i = i, energy = energy }
		end
	end
	table.sort(ranking, function(a, b)
		return a.energy == b.energy and a.i < b.i or a.energy > b.energy
	end)
	local chosen = {}
	for j = 1, math.min(n, #ranking) do
		local i = ranking[j].i
		chosen[i] = self:full_ranges(self.partials[i])
	end
	self:set_selection(chosen)
end

-- ─────────────────────────────────────
function loris:in_1_select_stable(atoms)
	local cents = self:number(atoms, "select_stable")
	if cents then
		self:select_tracks(function(_, b)
			return b.min_frequency > 0 and 1200 * math.log(b.max_frequency / b.min_frequency, 2) <= cents
		end)
	end
end

-- ─────────────────────────────────────
function loris:in_1_select_harmonic(atoms)
	self:select_harmonics(atoms, false)
end

-- ─────────────────────────────────────
function loris:in_1_select_inharmonic(atoms)
	self:select_harmonics(atoms, true)
end

-- ─────────────────────────────────────
-- Heuristic vibrato estimate: upward crossings of the mean pitch.
function loris:in_1_select_vibrato(atoms)
	local lo, hi, depth = atoms[1], atoms[2], atoms[3] or 15
	if
		#atoms < 2
		or #atoms > 3
		or not self:finite(lo)
		or not self:finite(hi)
		or lo <= 0
		or hi < lo
		or not self:finite(depth)
		or depth < 0
	then
		return self:fail("select_vibrato expects minimum Hz, maximum Hz, optional depth cents")
	end
	self:select_tracks(function(t, b)
		if b.min_frequency <= 0 or #t.breakpoints < 5 then
			return false
		end
		if 1200 * math.log(b.max_frequency / b.min_frequency, 2) < depth then
			return false
		end
		local mean = self:average(t, function(p)
			return math.log(p.frequency, 2)
		end)
		local first, last, count = nil, nil, 0
		for j = 2, #t.breakpoints do
			local a, z = t.breakpoints[j - 1], t.breakpoints[j]
			local x, y = math.log(a.frequency, 2) - mean, math.log(z.frequency, 2) - mean
			if x < 0 and y >= 0 then
				local time = self:lerp(a.time, z.time, -x / (y - x))
				first, last, count = first or time, time, count + 1
			end
		end
		if count < 3 or last <= first then
			return false
		end
		local rate = (count - 1) / (last - first)
		return rate >= lo and rate <= hi
	end)
end

-- ─────────────────────────────────────
function loris:in_1_select_label(atoms)
	if #atoms ~= 1 then
		return self:fail("select_label expects one label")
	end
	self:select_tracks(function(t)
		return t.label == atoms[1]
	end)
end

-- ╭─────────────────────────────────────╮
-- │           Transformations           │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_amplitude(atoms)
	local v = self:number(atoms, "amplitude")
	if v then
		local factor = 10 ^ (v / 20)
		if not self:finite(factor) then
			return self:fail("Amplitude gain out of range")
		end
		self:edit(function(p)
			p.amplitude = p.amplitude * factor
		end, false)
	end
end

-- ─────────────────────────────────────
function loris:in_1_gain(atoms)
	return self:in_1_amplitude(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_transpose(atoms)
	local v = self:number(atoms, "transpose")
	if v then
		self:edit(function(p)
			p.frequency = p.frequency * 2 ^ (v / 12)
		end, true)
	end
end

-- ─────────────────────────────────────
function loris:in_1_frequency_shift(atoms)
	local v = self:number(atoms, "frequency_shift")
	if v then
		self:edit(function(p)
			p.frequency = p.frequency + v
		end, true)
	end
end

-- ─────────────────────────────────────
function loris:in_1_time_shift(atoms)
	local v = self:number(atoms, "time_shift")
	if v then
		self:edit(function(p)
			p.time = p.time + v
		end, true)
	end
end

-- ─────────────────────────────────────
function loris:in_1_stretch(atoms)
	local factor, mode = atoms[1], atoms[2] or "independent"
	if
		#atoms < 1
		or #atoms > 2
		or not self:finite(factor)
		or factor <= 0
		or (mode ~= "independent" and mode ~= "proportional")
	then
		return self:fail("stretch expects factor > 0 and optional independent/proportional")
	end
	if mode == "independent" then
		return self:edit(function(p, _, _, _, first)
			p.time = first.time + (p.time - first.time) * factor
		end, true)
	end
	-- A proportional warp applies to the entire document, with the selected interval as anchor.
	local b = self:selection_bounds()
	if not b or b.max_time <= b.min_time then
		return self:fail("Select a nonzero time interval")
	end
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	local all = {}
	for i, t in ipairs(self.partials) do
		all[i] = self:full_ranges(t)
	end
	local out, err = self:transformed(self.partials, all, function(p)
		if p.time >= b.max_time then
			p.time = p.time + (factor - 1) * (b.max_time - b.min_time)
		elseif p.time > b.min_time then
			p.time = b.min_time + factor * (p.time - b.min_time)
		end
	end, true)
	if not out then
		return self:fail(err)
	end
	return self:commit(out, self.selected)
end

-- ─────────────────────────────────────
function loris:in_1_reverse()
	-- Reverse each contiguous selected run within its own time span.
	self:edit(function(_, track, j, r, first, last)
		local p = self:copy(track.breakpoints[r.first + r.last - j])
		p.time = first.time + last.time - p.time
		return p
	end, true)
end

-- ─────────────────────────────────────
function loris:in_1_frequency_flip(atoms)
	local b = self:selection_bounds()
	if not b then
		return self:fail("Nothing selected")
	end
	local center = (b.min_frequency + b.max_frequency) * 0.5
	if #atoms > 0 then
		center = self:number(atoms, "frequency_flip")
		if not center then
			return
		end
	end
	self:edit(function(p)
		p.frequency = 2 * center - p.frequency
	end, true)
end

-- ─────────────────────────────────────
function loris:in_1_fade_in()
	self:fade(true)
end

-- ─────────────────────────────────────
function loris:in_1_fade_out()
	self:fade(false)
end

-- ─────────────────────────────────────
function loris:in_1_bandwidth(atoms)
	local v = self:number(atoms, "bandwidth")
	if v and v >= 0 and v <= 1 then
		self:edit(function(p)
			p.bandwidth = v
		end, false)
	elseif v then
		self:fail("Bandwidth must be 0..1")
	end
end

-- ╭─────────────────────────────────────╮
-- │           Structural edits          │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_copy()
	self.clipboard = self:selection_tracks()
end

-- ─────────────────────────────────────
function loris:in_1_paste(atoms)
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	if not self.clipboard or #self.clipboard == 0 then
		return self:fail("Clipboard is empty")
	end
	local offset = 0
	if #atoms > 0 then
		offset = self:number(atoms, "paste")
		if not offset then
			return
		end
	end
	local out, sel = self:shallow(self.partials), {}
	for _, source in ipairs(self.clipboard) do
		local track = self:copy(source)
		for _, p in ipairs(track.breakpoints) do
			p.time = p.time + offset
		end
		if not self:valid_track(track) then
			return self:fail("Paste would create invalid times")
		end
		out[#out + 1] = track
		sel[#out] = self:full_ranges(track)
	end
	self:commit(out, sel, nil, true)
end

-- ─────────────────────────────────────
function loris:in_1_duplicate(atoms)
	self:in_1_copy()
	self:in_1_paste(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_delete()
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	if not next(self.selected) then
		return
	end
	local out = {}
	for i, track in ipairs(self.partials) do
		local ranges = self.selected[i]
		if not ranges then
			out[#out + 1] = track
		else
			local first = 1
			for _, r in ipairs(ranges) do
				if first < r.first then
					out[#out + 1] = self:slice(track, first, r.first - 1)
				end
				first = r.last + 1
			end
			if first <= #track.breakpoints then
				out[#out + 1] = self:slice(track, first, #track.breakpoints)
			end
		end
	end
	self:commit(out, {}, nil, true)
end

-- ─────────────────────────────────────
function loris:in_1_remove()
	return self:in_1_delete()
end

-- ─────────────────────────────────────
function loris:in_1_remove_partials(atoms)
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	local selection = self.selected
	if atoms and #atoms > 0 then
		selection = self:partials_between(atoms, "remove_partials")
	end
	if not selection or not next(selection) then
		return
	end
	local out = {}
	for i, track in ipairs(self.partials) do
		if not selection[i] then
			out[#out + 1] = track
		end
	end
	self:commit(out, {}, nil, true)
end

-- ─────────────────────────────────────
function loris:in_1_cut()
	self:in_1_copy()
	self:in_1_delete()
end

-- ─────────────────────────────────────
function loris:in_1_split(atoms)
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	local t = self:number(atoms, "split")
	if not t then
		return
	end
	local out, sel, changed = {}, {}, false
	for i, track in ipairs(self.partials) do
		local p = track.breakpoints
		if self.selected[i] and #p >= 2 and t > p[1].time and t < p[#p].time then
			local j = 2
			while p[j].time < t do
				j = j + 1
			end
			local a, b
			if p[j].time == t then
				a, b = self:slice(track, 1, j), self:slice(track, j, #p)
			else
				a, b = self:slice(track, 1, j - 1), self:slice(track, j, #p)
				local q = self:interpolated_point(p[j - 1], p[j], (t - p[j - 1].time) / (p[j].time - p[j - 1].time))
				a.breakpoints[#a.breakpoints + 1] = self:copy(q)
				table.insert(b.breakpoints, 1, q)
			end
			out[#out + 1] = a
			sel[#out] = self:full_ranges(a)
			out[#out + 1] = b
			sel[#out] = self:full_ranges(b)
			changed = true
		else
			out[#out + 1] = track
			sel[#out] = self.selected[i]
		end
	end
	if not changed then
		return self:fail("No selected partial crosses the split time")
	end
	self:commit(out, sel, nil, true)
end

-- ─────────────────────────────────────
function loris:in_1_join()
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	local tracks, out = {}, {}
	for i, track in ipairs(self.partials) do
		if self.selected[i] then
			local ranges = self.selected[i]
			if #ranges ~= 1 or ranges[1].first ~= 1 or ranges[1].last ~= #track.breakpoints then
				return self:fail("join requires complete partials (mode partial)")
			end
			tracks[#tracks + 1] = track
		else
			out[#out + 1] = track
		end
	end
	if #tracks < 2 then
		return self:fail("Select at least two complete partials")
	end
	table.sort(tracks, function(a, b)
		return a.breakpoints[1].time < b.breakpoints[1].time
	end)
	local joined = self:copy(tracks[1])
	for i = 2, #tracks do
		local p = tracks[i].breakpoints
		local last = joined.breakpoints[#joined.breakpoints]
		if p[1].time < last.time then
			return self:fail("Cannot join overlapping partials")
		end
		for j = p[1].time == last.time and 2 or 1, #p do
			joined.breakpoints[#joined.breakpoints + 1] = self:copy(p[j])
		end
	end
	if self.phase_mode == "recompute" then
		self:rephase(joined)
	end
	if not self:valid_track(joined) then
		return self:fail("Invalid joined partial")
	end
	out[#out + 1] = joined
	self:commit(out, { [#out] = self:full_ranges(joined) }, nil, true)
end

-- ╭─────────────────────────────────────╮
-- │           Display settings          │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_zoom_freq(atoms)
	self:configure_zoom(atoms, "freq")
end

-- ─────────────────────────────────────
function loris:in_1_zoom_time(atoms)
	self:configure_zoom(atoms, "time")
end

-- ─────────────────────────────────────
function loris:in_1_zoomfreq(atoms)
	return self:in_1_zoom_freq(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_zoomtime(atoms)
	return self:in_1_zoom_time(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_zoom_selection()
	local b = self:selection_bounds()
	if not b then
		return
	end
	local tp = math.max((b.max_time - b.min_time) * 0.04, 0.001)
	local fp = math.max((b.max_frequency - b.min_frequency) * 0.04, 1)
	b.min_time, b.max_time = math.max(0, b.min_time - tp), b.max_time + tp
	b.min_frequency, b.max_frequency =
		math.max(self.axis == "log" and 1e-6 or 0, b.min_frequency - fp), b.max_frequency + fp
	self.zoom = b
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_zoom()
	return self:in_1_zoom_selection()
end

-- ─────────────────────────────────────
function loris:in_1_resetzoom()
	self.zoom = nil
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_isolate_selection()
	if not next(self.selected) then
		return
	end
	self.isolation = {}
	for i in pairs(self.selected) do
		self.isolation[i] = true
	end
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_show_all()
	self.isolation = nil
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_frequency_scale(atoms)
	if #atoms ~= 1 or not self:choice_index("frequency_scale", atoms[1]) then
		return self:fail("frequency_scale expects linear or log")
	end
	self.axis = atoms[1]
	if self.axis == "log" and self.zoom and self.zoom.min_frequency and self.zoom.min_frequency <= 0 then
		self.zoom.min_frequency = math.min(20, self.zoom.max_frequency * 0.1)
	end
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_axis(atoms)
	return self:in_1_frequency_scale(atoms)
end

-- ─────────────────────────────────────
function loris:in_1_pan(atoms)
	if #atoms ~= 2 or not self:finite(atoms[1]) or not self:finite(atoms[2]) then
		return self:fail("pan expects seconds and Hz")
	end
	local v = self:plot_view()
	local dt, df = math.max(-v.min_time, atoms[1]), math.max((v.log and 1e-6 or 0) - v.min_frequency, atoms[2])
	self.zoom = {
		min_time = v.min_time + dt,
		max_time = v.max_time + dt,
		min_frequency = v.min_frequency + df,
		max_frequency = v.max_frequency + df,
	}
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_range_db(atoms)
	local v = self:number(atoms, "range_db")
	if not v then
		return false
	end
	if v <= 0 or v > 300 then
		return self:fail("range_db must be > 0 and <= 300")
	end
	self.range_db = v
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_contrast(atoms)
	local v = self:number(atoms, "contrast")
	if not v then
		return false
	end
	if v <= 0 or v > 10 then
		return self:fail("contrast must be > 0 and <= 10")
	end
	self.contrast = v
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_amp_reference(atoms)
	local v = atoms[1]
	if #atoms ~= 1 or (not self:choice_index("amp_reference", v) and not self:finite(v)) then
		return self:fail("amp_reference expects source, auto, fixed, or a dB value relative to amplitude 1")
	end
	if self:finite(v) then
		return self:in_1_reference_db(atoms, true)
	end
	self.reference_mode = v
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_reference_db(atoms, select_fixed)
	local v = self:number(atoms, "reference_db")
	if not v then
		return false
	end
	local amplitude = 10 ^ (v / 20)
	if not self:finite(amplitude) or amplitude <= 0 then
		return self:fail("Invalid amplitude reference")
	end
	self.fixed_amplitude = amplitude
	if select_fixed then
		self.reference_mode = "fixed"
	end
	if self.reference_mode == "fixed" then
		self:repaint()
	end
end

-- ─────────────────────────────────────
function loris:in_1_dots(atoms)
	local a = atoms[1]
	if #atoms ~= 1 or not self:choice_index("dots", a) then
		return self:fail("dots expects 0, 1, or auto")
	end
	self.dot_mode = a == 0 and "off" or a == 1 and "on" or "auto"
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_status(atoms)
	if #atoms ~= 1 or (atoms[1] ~= 0 and atoms[1] ~= 1) then
		return self:fail("status expects 0 or 1")
	end
	self.status = atoms[1] == 1
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_size(atoms)
	if #atoms ~= 2 or not self:finite(atoms[1]) or not self:finite(atoms[2]) then
		return self:fail("size expects width height")
	end
	self:set_size(math.max(MIN_WIDTH, atoms[1]), math.max(MIN_HEIGHT, atoms[2]))
	self:repaint()
end

-- ─────────────────────────────────────
function loris:in_1_selection_color(atoms)
	local color = atoms[1]
	if #atoms ~= 1 or type(color) ~= "string" or not color:match("^#%x%x%x%x%x%x$") then
		return self:fail("selection_color expects #RRGGBB")
	end
	self.selection_color =
		{ tonumber(color:sub(2, 3), 16), tonumber(color:sub(4, 5), 16), tonumber(color:sub(6, 7), 16) }
	self:repaint(2)
	self:repaint(3)
end

-- ─────────────────────────────────────
function loris:in_1_edit_output(atoms)
	if #atoms ~= 1 or not self:choice_index("edit_output", atoms[1]) then
		return self:fail("edit_output expects all, selection or none")
	end
	self.edit_output = atoms[1]
end

-- ─────────────────────────────────────
function loris:in_1_phase_mode(atoms)
	if #atoms ~= 1 or not self:choice_index("phase_mode", atoms[1]) then
		return self:fail("phase_mode expects keep or recompute")
	end
	self.phase_mode = atoms[1]
end

-- ╭─────────────────────────────────────╮
-- │     Mouse and selection settings    │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_selection_mode(atoms)
	if #atoms ~= 1 or not self:choice_index("selection_mode", atoms[1]) then
		return self:fail("selection_mode expects replace, add, subtract or toggle")
	end
	self.selection_mode = atoms[1]
	self:repaint(3)
end

-- ─────────────────────────────────────
function loris:in_1_rect_scope(atoms)
	if #atoms ~= 1 or not self:choice_index("rect_scope", atoms[1]) then
		return self:fail("rect_scope expects points or partials")
	end
	self.rect_scope = atoms[1]
end

-- ─────────────────────────────────────
function loris:in_1_mode(atoms)
	if #atoms ~= 1 or not self:choice_index("mode", atoms[1]) then
		return self:fail("Unknown mouse mode")
	end
	if self.drag then
		self:in_1_cancel()
	end
	self.mode = atoms[1]
	self:repaint(3)
end

-- ╭─────────────────────────────────────╮
-- │    Cursor and transport messages    │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_cursor_output(atoms)
	if #atoms ~= 1 or (atoms[1] ~= 0 and atoms[1] ~= 1) then
		return self:fail("cursor_output expects 0 or 1")
	end
	self.cursor_output = atoms[1] == 1
end

-- ─────────────────────────────────────
function loris:in_1_inspect(atoms)
	if #atoms == 0 then
		self:emit_cursor()
		return
	end
	if #atoms ~= 2 or not self:finite(atoms[1]) or not self:finite(atoms[2]) then
		return self:fail("inspect expects time and frequency")
	end
	local v = self:plot_view()
	local x, y = self:plot_position(v, atoms[1], atoms[2])
	local auto = self.cursor_output
	self.cursor_output = false
	self:update_cursor(x, y, v)
	self.cursor_output = auto
	self:emit_cursor()
	self:repaint(3)
end

-- ─────────────────────────────────────
function loris:in_1_playhead(atoms)
	if #atoms == 1 and atoms[1] == "off" then
		self:update_playhead(nil, self.playing)
		return
	end
	local v = self:number(atoms, "playhead")
	if v and v >= 0 then
		self:update_playhead(v, self.playing)
	elseif v then
		self:fail("playhead expects nonnegative seconds or off")
	end
end

-- ─────────────────────────────────────
function loris:in_1_prepare()
	if self.receiving or self.current then
		return self:fail("Finish receiving partials before preparing playback")
	end
	self:prepare_playback(true)
end

-- ─────────────────────────────────────
function loris:in_1_play(atoms)
	if self.receiving or self.current then
		return self:fail("Finish receiving partials before playback")
	end
	local cue
	if #atoms > 0 then
		cue = self:transport_time(atoms, "play")
		if cue == nil then
			return
		end
		self:update_playhead(cue, self.playing)
	end
	self:send_playback("play", cue and { cue } or {})
end

-- ─────────────────────────────────────
function loris:in_1_play_selection()
	if self.receiving or self.current then
		return self:fail("Finish receiving partials before playback")
	end
	local runs, start = {}, math.huge
	for i, track in ipairs(self.partials) do
		for _, range in ipairs(self.selected[i] or {}) do
			local first = track.breakpoints[range.first].time
			runs[#runs + 1] = i
			runs[#runs + 1] = first
			runs[#runs + 1] = track.breakpoints[range.last].time
			start = math.min(start, first)
		end
	end
	if #runs > 0 then
		self:update_playhead(start, false)
		self:send_playback("_play_selection", runs)
	end
end

-- ─────────────────────────────────────
function loris:in_1_pause()
	self:update_playhead(self.playhead, false)
	self:send_playback("pause", {})
end

-- ─────────────────────────────────────
function loris:in_1_stop()
	self:update_playhead(self.max_time > 0 and 0 or nil, false)
	self:send_playback("stop", {})
end

-- ─────────────────────────────────────
function loris:in_1_seek(atoms)
	local t = self:transport_time(atoms, "seek")
	if t then
		self:update_playhead(t, self.playing)
		self:send_playback("seek", { t })
	end
end

-- ─────────────────────────────────────
function loris:in_1_speed(atoms)
	local rate = atoms[1]
	if #atoms ~= 1 or not self:valid_speed(rate) then
		return self:fail("speed expects a positive finite playback multiplier")
	end
	self.speed = rate
	self:repaint()
	self:send_playback("speed", { rate })
end

-- ╭─────────────────────────────────────╮
-- │           Drawing settings          │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:in_1_draw_amplitude(atoms)
	local v = self:number(atoms, "draw_amplitude")
	if not v then
		return false
	end
	if not self:finite(10 ^ (v / 20)) then
		return self:fail("Invalid draw amplitude")
	end
	self.draw_amplitude_db = v
end

-- ─────────────────────────────────────
function loris:in_1_draw_bandwidth(atoms)
	local v = self:number(atoms, "draw_bandwidth")
	if not v then
		return false
	end
	if v < 0 or v > 1 then
		return self:fail("draw_bandwidth must be 0..1")
	end
	self.draw_bandwidth = v
end

-- ─────────────────────────────────────
function loris:in_1_draw_velocity(atoms)
	if #atoms ~= 1 or (atoms[1] ~= 0 and atoms[1] ~= 1) then
		return self:fail("draw_velocity expects 0 or 1")
	end
	self.draw_velocity = atoms[1] == 1
end

-- ─────────────────────────────────────
function loris:in_1_cancel()
	local d = self.drag
	if d then
		self:restore(d.base)
	end
end

-- ─────────────────────────────────────
function loris:in_1_reload()
	self:in_1_begin()
	self:dofilex(self._scriptname)
	self:initialize(nil, self.get_args and self:get_args())
end

-- ╭─────────────────────────────────────╮
-- │             Properties              │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:properties(p)
	local width, height = self:get_size()

	p:new_frame("Display", 3)
	p:add_int("Width (px)", "property_width", width, MIN_WIDTH)
	p:add_int("Height (px)", "property_height", height, MIN_HEIGHT)
	p:add_color("Selection color", "property_selection_color", self:color_hex(self.selection_color))
	self:add_choice(p, "Frequency scale", "frequency_scale", self.axis)
	self:add_choice(p, "Breakpoint markers", "dots", self:dot_option())
	p:add_check("Show status", "property_status", self.status)

	p:new_frame("Amplitude display", 4)
	p:add_float("Range (dB)", "property_range_db", self.range_db, 0, 300)
	p:add_float("Contrast", "property_contrast", self.contrast, 0, 10)
	self:add_choice(p, "Reference", "amp_reference", self.reference_mode)
	p:add_float("Fixed reference (dB)", "property_reference_db", self:db(self.fixed_amplitude))

	p:new_frame("Selection", 4)
	self:add_choice(p, "Mouse tool", "mode", self.mode)
	self:add_choice(p, "Rectangle selects", "rect_scope", self.rect_scope)
	self:add_choice(p, "Combine selections", "selection_mode", self.selection_mode)
	p:add_check("Output cursor", "property_cursor_output", self.cursor_output)

	p:new_frame("Editing", 3)
	self:add_choice(p, "Edit output", "edit_output", self.edit_output)
	self:add_choice(p, "Phase after edits", "phase_mode", self.phase_mode)
	p:add_int("Undo steps", "property_history_limit", self.history_limit, 0, 200)

	p:new_frame("Drawing", 3)
	p:add_float("Amplitude (dB)", "property_draw_amplitude", self.draw_amplitude_db)
	p:add_float("Bandwidth", "property_draw_bandwidth", self.draw_bandwidth, 0, 1)
	p:add_check("Velocity affects amplitude", "property_draw_velocity", self.draw_velocity)
end

-- ─────────────────────────────────────
function loris:choice_index(name, value)
	for index, choice in ipairs(CHOICES[name]) do
		if choice[1] == value then
			return index
		end
	end
end

-- ─────────────────────────────────────
function loris:add_choice(p, label, name, value)
	local labels = {}
	for index, choice in ipairs(CHOICES[name]) do
		labels[index] = choice[2]
	end
	p:add_combo(label, "property_" .. name, self:choice_index(name, value), labels)
end

-- ─────────────────────────────────────
function loris:color_hex(color)
	return string.format("#%02x%02x%02x", table.unpack(color))
end

-- ─────────────────────────────────────
function loris:dot_option()
	return self.dot_mode == "on" and 1 or self.dot_mode == "off" and 0 or "auto"
end

-- ─────────────────────────────────────
function loris:save_property(name, value)
	local args = self:get_args() or {}
	args[1], args[2] = args[1] or DEFAULT_WIDTH, args[2] or DEFAULT_HEIGHT
	if type(name) == "number" then
		args[name] = value
	else
		local flag = "-" .. name
		local index = #args + 1
		for i = #args - 1, 3, -1 do
			if args[i] == flag then
				index = i
				break
			end
		end
		args[index], args[index + 1] = flag, value
	end
	self:set_args(args)
	local canvas = self.canvas and self:canvas()
	if canvas and canvas.document then
		canvas:document():send("dirty", { 1 })
	end
end

-- ─────────────────────────────────────
function loris:set_property(name, value, previous)
	if value ~= previous and self["in_1_" .. name](self, { value }) ~= false then
		self:save_property(name, value)
	end
end

-- ─────────────────────────────────────
function loris:set_choice(name, index, previous)
	local choice = CHOICES[name][index]
	if choice then
		self:set_property(name, choice[1], previous)
	end
end

-- ─────────────────────────────────────
function loris:property_width(value)
	local width, height = self:get_size()
	if value ~= width and self:in_1_size({ value, height }) ~= false then
		local new_width = self:get_size()
		self:save_property(1, new_width)
	end
end

-- ─────────────────────────────────────
function loris:property_height(value)
	local width, height = self:get_size()
	if value ~= height and self:in_1_size({ width, value }) ~= false then
		local _, new_height = self:get_size()
		self:save_property(2, new_height)
	end
end

-- ─────────────────────────────────────
function loris:property_selection_color(color)
	self:set_property("selection_color", self:color_hex(color), self:color_hex(self.selection_color))
end

-- ─────────────────────────────────────
function loris:property_frequency_scale(index)
	self:set_choice("frequency_scale", index, self.axis)
end

-- ─────────────────────────────────────
function loris:property_dots(index)
	self:set_choice("dots", index, self:dot_option())
end

-- ─────────────────────────────────────
function loris:property_status(value)
	self:set_property("status", value, self.status and 1 or 0)
end

-- ─────────────────────────────────────
function loris:property_range_db(value)
	self:set_property("range_db", value, self.range_db)
end

-- ─────────────────────────────────────
function loris:property_contrast(value)
	self:set_property("contrast", value, self.contrast)
end

-- ─────────────────────────────────────
function loris:property_amp_reference(index)
	self:set_choice("amp_reference", index, self.reference_mode)
end

-- ─────────────────────────────────────
function loris:property_reference_db(value)
	self:set_property("reference_db", value, self:db(self.fixed_amplitude))
end

-- ─────────────────────────────────────
function loris:property_mode(index)
	self:set_choice("mode", index, self.mode)
end

-- ─────────────────────────────────────
function loris:property_rect_scope(index)
	self:set_choice("rect_scope", index, self.rect_scope)
end

-- ─────────────────────────────────────
function loris:property_selection_mode(index)
	self:set_choice("selection_mode", index, self.selection_mode)
end

-- ─────────────────────────────────────
function loris:property_cursor_output(value)
	self:set_property("cursor_output", value, self.cursor_output and 1 or 0)
end

-- ─────────────────────────────────────
function loris:property_edit_output(index)
	self:set_choice("edit_output", index, self.edit_output)
end

-- ─────────────────────────────────────
function loris:property_phase_mode(index)
	self:set_choice("phase_mode", index, self.phase_mode)
end

-- ─────────────────────────────────────
function loris:property_history_limit(value)
	self:set_property("history_limit", value, self.history_limit)
end

-- ─────────────────────────────────────
function loris:property_draw_amplitude(value)
	self:set_property("draw_amplitude", value, self.draw_amplitude_db)
end

-- ─────────────────────────────────────
function loris:property_draw_bandwidth(value)
	self:set_property("draw_bandwidth", value, self.draw_bandwidth)
end

-- ─────────────────────────────────────
function loris:property_draw_velocity(value)
	self:set_property("draw_velocity", value, self.draw_velocity and 1 or 0)
end

-- ╭─────────────────────────────────────╮
-- │              Utilities              │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:finite(v)
	return type(v) == "number" and v == v and math.abs(v) < math.huge
end

-- ─────────────────────────────────────
function loris:clamp(v, lo, hi)
	return math.max(lo, math.min(hi, v))
end

-- ─────────────────────────────────────
function loris:lerp(a, b, t)
	return a + (b - a) * t
end

-- ─────────────────────────────────────
function loris:copy(v)
	if type(v) ~= "table" then
		return v
	end
	local out = {}
	for k, x in pairs(v) do
		out[k] = self:copy(x)
	end
	return out
end

-- ─────────────────────────────────────
function loris:shallow(v)
	local out = {}
	for k, x in pairs(v or {}) do
		out[k] = x
	end
	return out
end

-- ─────────────────────────────────────
function loris:db(a)
	return a > 0 and 20 * math.log(a, 10) or -math.huge
end

-- ─────────────────────────────────────
function loris:valid_point(p)
	return type(p) == "table"
		and self:finite(p.time)
		and p.time >= 0
		and self:finite(p.frequency)
		and p.frequency >= 0
		and self:finite(p.amplitude)
		and p.amplitude >= 0
		and (p.phase == nil or self:finite(p.phase))
		and (p.bandwidth == nil or (self:finite(p.bandwidth) and p.bandwidth >= 0 and p.bandwidth <= 1))
end

-- ─────────────────────────────────────
function loris:valid_track(track)
	local last = -math.huge
	for _, p in ipairs(track.breakpoints) do
		if not self:valid_point(p) or p.time <= last then
			return false
		end
		last = p.time
	end
	return true
end

-- ─────────────────────────────────────
function loris:phase_wrap(p)
	return (p + math.pi) % TWO_PI - math.pi
end

-- ─────────────────────────────────────
-- Reconstruct continuous phase from the modified frequency trajectories.
function loris:rephase(track)
	local points = track.breakpoints
	if #points == 0 then
		return
	end
	points[1].phase = self:phase_wrap(points[1].phase or 0)
	for i = 2, #points do
		local a, b = points[i - 1], points[i]
		b.phase = self:phase_wrap(a.phase + math.pi * (a.frequency + b.frequency) * (b.time - a.time))
	end
end

-- ─────────────────────────────────────
function loris:interpolated_point(a, b, u)
	local p = self:copy(a)
	p.time = self:lerp(a.time, b.time, u)
	p.frequency = self:lerp(a.frequency, b.frequency, u)
	p.amplitude = self:lerp(a.amplitude, b.amplitude, u)
	p.bandwidth = self:lerp(a.bandwidth or 0, b.bandwidth or 0, u)
	local dt = b.time - a.time
	local phase0 = a.phase or 0
	local expected = phase0 + math.pi * (a.frequency + b.frequency) * dt
	local residual = self:phase_wrap((b.phase or 0) - expected)
	p.phase = self:phase_wrap(
		phase0 + TWO_PI * dt * (a.frequency * u + 0.5 * (b.frequency - a.frequency) * u * u) + residual * u
	)
	return p
end

-- ─────────────────────────────────────
function loris:slice(track, first, last)
	local out = {}
	for k, v in pairs(track) do
		if k ~= "breakpoints" then
			out[k] = self:copy(v)
		end
	end
	out.breakpoints = {}
	for i = first, last do
		out.breakpoints[#out.breakpoints + 1] = self:copy(track.breakpoints[i])
	end
	return out
end

-- ─────────────────────────────────────
-- Selection is a table of sorted, disjoint, inclusive index ranges per track.
function loris:full_ranges(track)
	local n = #track.breakpoints
	return n > 0 and { { first = 1, last = n } } or nil
end

-- ─────────────────────────────────────
function loris:ranges_from_mask(mask, n)
	local ranges, first = {}, nil
	for i = 1, n + 1 do
		if i <= n and mask[i] then
			first = first or i
		elseif first then
			ranges[#ranges + 1] = { first = first, last = i - 1 }
			first = nil
		end
	end
	return #ranges > 0 and ranges or nil
end

-- ─────────────────────────────────────
function loris:range_mask(ranges)
	local mask = {}
	for _, r in ipairs(ranges or {}) do
		for j = r.first, r.last do
			mask[j] = true
		end
	end
	return mask
end

-- ─────────────────────────────────────
function loris:selected_at(ranges, j)
	local lo, hi = 1, #(ranges or {})
	while lo <= hi do
		local mid = math.floor((lo + hi) / 2)
		local r = ranges[mid]
		if j < r.first then
			hi = mid - 1
		elseif j > r.last then
			lo = mid + 1
		else
			return true
		end
	end
	return false
end

-- ╭─────────────────────────────────────╮
-- │       Data and history helpers      │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:fail(message)
	self:error("[x.loris.partials] " .. message)
	return false
end

-- ─────────────────────────────────────
function loris:reset_analysis()
	self.partials, self.selected = {}, {}
	self.undo_stack, self.redo_stack = {}, {}
	self.current, self.zoom, self.isolation = nil, nil, nil
	self.drag, self.selection_rect, self.lasso, self.cursor = nil, nil, nil, nil
	self.playhead, self.playing, self.receiving = nil, false, false
	self.synthesizing = false
	self.max_time, self.max_frequency, self.max_amplitude = 0, 0, 0
	self.source_amplitude = 0
	self.bounds_cache = {}
end

-- ─────────────────────────────────────
function loris:analysis_path(atoms, method)
	local name = atoms[1]
	if #atoms ~= 1 or type(name) ~= "string" or name == "" then
		self:fail(method .. " expects a file name")
		return nil
	end
	if name:match("^[/\\]") or name:match("^%a:[/\\]") then
		return name
	end
	return self._canvaspath .. name
end

-- ─────────────────────────────────────
function loris:load_analysis(data)
	if type(data) ~= "table" then
		return self:fail("Expected a PartialList")
	end
	local partials = data.partials or data
	if type(partials) ~= "table" or (#partials == 0 and next(partials) ~= nil) then
		return self:fail("Expected a PartialList")
	end
	local tracks = {}
	for i, track in ipairs(partials) do
		if type(track) ~= "table" or type(track.breakpoints) ~= "table" or not self:valid_track(track) then
			return self:fail("Invalid or unordered partial " .. i)
		end
		tracks[i] = self:copy(track)
		for _, p in ipairs(tracks[i].breakpoints) do
			p.phase, p.bandwidth = p.phase or 0, p.bandwidth or 0
		end
	end

	self:reset_analysis()
	self.partials = tracks
	local transport = data.transport
	if type(transport) == "table" then
		if self:valid_speed(transport.speed) then
			self.speed = transport.speed
		end
		if self:finite(transport.playhead) and transport.playhead >= 0 then
			self.playhead = transport.playhead
		end
	end
	self:in_1_finish()
end

-- ─────────────────────────────────────
function loris:next_playback_revision()
	self.playback_revision = self.playback_revision % 16777215 + 1
end

-- ─────────────────────────────────────
function loris:unlink_playback()
	for bridge in pairs(self.playback_bridges) do
		bridge:set_playback_editor(nil)
	end
end

-- ─────────────────────────────────────
function loris:finalize()
	self:unlink_playback()
end

-- ─────────────────────────────────────
function loris:prepare_playback(publish)
	self:next_playback_revision()
	local cue = self.playhead and math.min(self.playhead, self.max_time)
	self:update_synthesis_status(false)
	self:update_playhead(cue, false)
	local settings = { self.playback_address, self.playback_revision, self.speed, cue or 0 }
	if publish then
		self:unlink_playback()
		self:emit_tracks(self.partials, { editor = self, settings = settings })
	else
		for bridge in pairs(self.playback_bridges) do
			bridge:stream(self.partials, settings)
		end
	end
end

-- ─────────────────────────────────────
function loris:send_playback(selector, atoms)
	local message = { self.playback_address, selector }
	for i, atom in ipairs(atoms) do
		message[i + 2] = atom
	end
	for bridge in pairs(self.playback_bridges) do
		bridge:outlet(1, "_control", message)
	end
end

-- ─────────────────────────────────────
function loris:valid_speed(speed)
	return self:finite(speed) and speed > 0
end

-- ─────────────────────────────────────
function loris:transport_time(atoms, method)
	local t = self:number(atoms, method)
	if t and t < 0 then
		self:fail(method .. " expects nonnegative seconds")
		return nil
	end
	return t and math.min(t, self.max_time)
end

-- ─────────────────────────────────────
function loris:receive_playback(selector, atoms)
	if selector ~= "_transport" or atoms[1] ~= self.playback_revision or not self:finite(atoms[2]) then
		return
	end
	local speed = atoms[4]
	if self:valid_speed(speed) and speed ~= self.speed then
		self.speed = speed
		self:repaint()
	end
	local time = #self.partials > 0 and self:clamp(atoms[2], 0, self.max_time) or nil
	self:update_playhead(time, atoms[3] == 1)
	self:update_synthesis_status(atoms[5] == 1)
end

-- ─────────────────────────────────────
function loris:update_synthesis_status(active)
	if self.synthesizing ~= active then
		self.synthesizing = active
		self:repaint(3)
	end
end

-- ─────────────────────────────────────
function loris:update_playhead(time, playing)
	if time ~= self.playhead or playing ~= self.playing then
		local old_start = self:time_view()
		self.playhead, self.playing = time, playing
		if old_start ~= self:time_view() then
			self:repaint()
		else
			self:repaint(3)
		end
	end
end

-- ─────────────────────────────────────
function loris:recalculate_bounds()
	local max_time, max_frequency, max_amplitude = 0, 0, 0
	local cache = {}
	for i, track in ipairs(self.partials) do
		local bounds =
			{ min_time = math.huge, max_time = -math.huge, min_frequency = math.huge, max_frequency = -math.huge }
		for _, p in ipairs(track.breakpoints) do
			bounds.min_time = math.min(bounds.min_time, p.time)
			bounds.max_time = math.max(bounds.max_time, p.time)
			bounds.min_frequency = math.min(bounds.min_frequency, p.frequency)
			bounds.max_frequency = math.max(bounds.max_frequency, p.frequency)
			max_amplitude = math.max(max_amplitude, p.amplitude)
		end
		max_time = math.max(max_time, bounds.max_time)
		max_frequency = math.max(max_frequency, bounds.max_frequency)
		cache[i] = bounds
	end
	self.max_time, self.max_frequency, self.max_amplitude = max_time, max_frequency, max_amplitude
	self.bounds_cache = cache
end

-- ─────────────────────────────────────
function loris:emit_tracks(tracks, playback)
	-- Never hand mutable editor/history tables to an external object.
	local dddd = bhack.dddd:new_from_table(self, self:copy(tracks))
	-- Keep playback metadata on the live message so the PartialList stays a plain list.
	dddd._loris = playback
	dddd:output(1)
end

-- ─────────────────────────────────────
function loris:selection_tracks(partials, selected)
	local out = {}
	for i, track in ipairs(partials or self.partials) do
		for _, r in ipairs((selected or self.selected)[i] or {}) do
			out[#out + 1] = self:slice(track, r.first, r.last)
		end
	end
	return out
end

-- ─────────────────────────────────────
function loris:output_selected()
	self:emit_tracks(self:selection_tracks(self.partials, self.selected), { editor = self, data_only = true })
end

-- ─────────────────────────────────────
function loris:after_edit()
	self:prepare_playback(self.edit_output == "all")
	if self.edit_output == "selection" then
		self:output_selected()
	end
end

-- ─────────────────────────────────────
function loris:snapshot()
	-- Tracks are copy-on-write; snapshots share only immutable track tables.
	return {
		partials = self.partials,
		selected = self.selected,
		zoom = self:copy(self.zoom),
		isolation = self:copy(self.isolation),
	}
end

-- ─────────────────────────────────────
function loris:push_history(stack, state)
	if self.history_limit == 0 then
		return
	end
	stack[#stack + 1] = state
	while #stack > self.history_limit do
		table.remove(stack, 1)
	end
end

-- ─────────────────────────────────────
function loris:restore(state)
	self.partials, self.selected = state.partials, state.selected
	self.zoom, self.isolation = self:copy(state.zoom), self:copy(state.isolation)
	self.current, self.drag, self.cursor = nil, nil, nil
	self.selection_rect, self.lasso = nil, nil
	self:recalculate_bounds()
	self:repaint()
end

-- ─────────────────────────────────────
function loris:commit(partials, selected, before, structural)
	self:push_history(self.undo_stack, before or self:snapshot())
	self.redo_stack = {}
	self.partials, self.selected = partials, selected
	if structural then
		self.isolation = nil
	end
	if #partials == 0 then
		self.zoom = nil
		self.playhead = nil
	end
	self.current, self.cursor, self.receiving = nil, nil, false
	self:recalculate_bounds()
	self:repaint()
	self:after_edit()
	return true
end

-- ╭─────────────────────────────────────╮
-- │       Selection and statistics      │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:is_visible(i)
	return not self.isolation or self.isolation[i] == true
end

-- ─────────────────────────────────────
function loris:set_selection(selection, operation)
	local mode = operation or self.selection_mode
	local out = {}
	if mode == "replace" then
		out = selection
	else
		for i, track in ipairs(self.partials) do
			local a, b = self:range_mask(self.selected[i]), self:range_mask(selection[i])
			for j in pairs(b) do
				if mode == "add" then
					a[j] = true
				elseif mode == "subtract" then
					a[j] = nil
				elseif mode == "toggle" then
					a[j] = not a[j] or nil
				end
			end
			out[i] = self:ranges_from_mask(a, #track.breakpoints)
		end
	end
	self.selected = out
	self.selection_rect, self.lasso = nil, nil
	self:repaint(2)
	self:repaint(3)
	self:output_selected()
end

-- ─────────────────────────────────────
function loris:matching_tracks(predicate)
	local chosen = {}
	for i, track in ipairs(self.partials) do
		if #track.breakpoints > 0 and predicate(track, self.bounds_cache[i], i) then
			chosen[i] = self:full_ranges(track)
		end
	end
	return chosen
end

-- ─────────────────────────────────────
function loris:select_tracks(predicate)
	self:set_selection(self:matching_tracks(predicate))
end

-- ─────────────────────────────────────
function loris:partials_between(atoms, name)
	local low_hz, high_hz = self:interval(atoms, name)
	if not low_hz then
		return nil
	end
	self:in_1_cancel()
	return self:matching_tracks(function(_, bounds)
		return bounds.min_frequency >= low_hz and bounds.max_frequency <= high_hz
	end)
end

-- ─────────────────────────────────────
function loris:select_points(predicate, visible_only)
	local chosen = {}
	for i, track in ipairs(self.partials) do
		if not visible_only or self:is_visible(i) then
			local mask = {}
			for j, p in ipairs(track.breakpoints) do
				if predicate(p, i, j) then
					mask[j] = true
				end
			end
			chosen[i] = self:ranges_from_mask(mask, #track.breakpoints)
		end
	end
	return chosen
end

-- ─────────────────────────────────────
function loris:number(atoms, name)
	if #atoms ~= 1 or not self:finite(atoms[1]) then
		self:fail(name .. " expects one finite number")
		return nil
	end
	return atoms[1]
end

-- ─────────────────────────────────────
function loris:interval(atoms, name)
	local a, b = atoms[1], atoms[2]
	if #atoms ~= 2 or not self:finite(a) or not self:finite(b) or a > b or not self:finite(b - a) then
		self:fail(name .. " expects increasing bounds")
		return nil
	end
	return a, b
end

-- ─────────────────────────────────────
-- Time-weighted trapezoidal average of a piecewise linear parameter.
function loris:integral(track, fn)
	local p = track.breakpoints
	if #p == 0 then
		return 0, 0
	end
	if #p == 1 then
		return 0, 0
	end
	local sum = 0
	for i = 2, #p do
		sum = sum + (fn(p[i - 1]) + fn(p[i])) * 0.5 * (p[i].time - p[i - 1].time)
	end
	return sum, p[#p].time - p[1].time
end

-- ─────────────────────────────────────
function loris:average(track, fn)
	local sum, duration = self:integral(track, fn)
	return duration > 0 and sum / duration or (#track.breakpoints > 0 and fn(track.breakpoints[1]) or 0)
end

-- ─────────────────────────────────────
-- Exact integral of squared, piecewise-linear amplitude.
function loris:track_energy(track)
	local points, sum = track.breakpoints, 0
	for j = 2, #points do
		local a, b = points[j - 1], points[j]
		sum = sum + (b.time - a.time) * (a.amplitude ^ 2 + a.amplitude * b.amplitude + b.amplitude ^ 2) / 3
	end
	return sum
end

-- ─────────────────────────────────────
function loris:rms_db(track)
	local p = track.breakpoints
	if #p == 1 then
		return self:db(p[1].amplitude)
	end
	if #p == 0 then
		return -math.huge
	end
	return self:db(math.sqrt(self:track_energy(track) / (p[#p].time - p[1].time)))
end

-- ─────────────────────────────────────
function loris:select_harmonics(atoms, invert)
	local f0, tolerance = atoms[1], atoms[2] or 20
	if #atoms < 1 or #atoms > 2 or not self:finite(f0) or f0 <= 0 or not self:finite(tolerance) or tolerance < 0 then
		return self:fail("select_harmonic expects fundamental Hz and optional tolerance in cents")
	end
	self:select_tracks(function(t)
		local f = self:average(t, function(p)
			return p.frequency
		end)
		local n = math.max(1, math.floor(f / f0 + 0.5))
		local matches = f > 0 and math.abs(1200 * math.log(f / (n * f0), 2)) <= tolerance
		return matches ~= invert
	end)
end

-- ─────────────────────────────────────
function loris:selection_bounds(selected, partials)
	local bounds =
		{ min_time = math.huge, max_time = -math.huge, min_frequency = math.huge, max_frequency = -math.huge }
	for i, ranges in pairs(selected or self.selected) do
		local track = (partials or self.partials)[i]
		for _, r in ipairs(ranges) do
			for j = r.first, r.last do
				local p = track.breakpoints[j]
				bounds.min_time, bounds.max_time = math.min(bounds.min_time, p.time), math.max(bounds.max_time, p.time)
				bounds.min_frequency, bounds.max_frequency =
					math.min(bounds.min_frequency, p.frequency), math.max(bounds.max_frequency, p.frequency)
			end
		end
	end
	return bounds.min_time ~= math.huge and bounds or nil
end

-- ╭─────────────────────────────────────╮
-- │           Editing helpers           │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
-- Build a candidate without changing the source or its undo snapshot.
function loris:transformed(source, selected, fn, change_phase)
	if not next(selected) then
		return nil, "Nothing selected"
	end
	local out = self:shallow(source)
	for i, ranges in pairs(selected) do
		local original = source[i]
		local track = self:copy(original)
		for _, r in ipairs(ranges) do
			local first, last = original.breakpoints[r.first], original.breakpoints[r.last]
			for j = r.first, r.last do
				local p = fn(track.breakpoints[j], original, j, r, first, last)
				if p then
					track.breakpoints[j] = p
				end
			end
		end
		if not self:valid_track(track) then
			return nil, "Edit would create invalid or non-increasing breakpoints"
		end
		if change_phase and self.phase_mode == "recompute" then
			self:rephase(track)
		end
		if not self:valid_track(track) then
			return nil, "Invalid phase after edit"
		end
		out[i] = track
	end
	return out
end

-- ─────────────────────────────────────
function loris:edit(fn, change_phase)
	if self.current then
		return self:fail("Finish receiving partials before editing")
	end
	local out, err = self:transformed(self.partials, self.selected, fn, change_phase)
	if not out then
		return self:fail(err)
	end
	return self:commit(out, self.selected)
end

-- ─────────────────────────────────────
function loris:fade(increasing)
	self:edit(function(p, _, _, _, first, last)
		if last.time > first.time then
			local a = (p.time - first.time) / (last.time - first.time)
			p.amplitude = p.amplitude * (increasing and a or 1 - a)
		end
	end, false)
end

-- ╭─────────────────────────────────────╮
-- │       Display and coordinates       │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:time_view()
	local zoom = self.zoom
	if zoom and zoom.min_time then
		return zoom.min_time, zoom.max_time
	end
	if self.max_time <= 0 then
		return 0, 1
	end
	if self.speed < 1 and self.drag and self.drag.mode ~= "pan" then
		return self.drag.view.min_time, self.drag.view.max_time
	end
	local span = math.max(1e-9, self.max_time * math.min(self.speed, 1))
	local time = self:clamp(self.playhead or 0, 0, self.max_time)
	local first = math.max(0, math.min(math.floor(time / span) * span, self.max_time - span))
	return first, first + span
end

-- ─────────────────────────────────────
function loris:plot_view()
	-- Keep the viewport fixed during edit previews.
	if self.drag and EDIT_MODES[self.drag.mode] then
		return self.drag.view
	end
	local w, h = self:get_size()
	local z = self.zoom or {}
	local left, top = 45, 8
	local width, height = math.max(w - left - 9, 1), math.max(h - top - (self.status and 35 or 20), 1)
	local t0, t1 = self:time_view()
	local f0 = z.min_frequency or (self.axis == "log" and 20 or 0)
	local f1 = z.max_frequency or (self.max_frequency > f0 and self.max_frequency or math.max(2000, f0 + 1))
	if self.axis == "log" then
		f0 = math.max(f0, 1e-6)
	end
	f1 = math.max(f1, f0 + math.max(math.abs(f0) * 1e-9, 1e-6))
	t1 = math.max(t1, t0 + math.max(math.abs(t0) * 1e-9, 1e-9))
	local y0, y1 = f0, f1
	if self.axis == "log" then
		y0, y1 = math.log(f0), math.log(f1)
	end
	return {
		left = left,
		top = top,
		right = left + width,
		bottom = top + height,
		width = width,
		height = height,
		min_time = t0,
		max_time = t1,
		min_frequency = f0,
		max_frequency = f1,
		time_span = t1 - t0,
		y0 = y0,
		y1 = y1,
		log = self.axis == "log",
	}
end

-- ─────────────────────────────────────
function loris:plot_position(view, t, f)
	local fy = view.log and math.log(math.max(f, 1e-300)) or f
	return view.left + (t - view.min_time) / view.time_span * view.width,
		view.bottom - (fy - view.y0) / (view.y1 - view.y0) * view.height
end

-- ─────────────────────────────────────
function loris:data_position(view, x, y)
	local t = self:lerp(view.min_time, view.max_time, (x - view.left) / view.width)
	local f = self:lerp(view.y0, view.y1, (view.bottom - y) / view.height)
	return t, view.log and math.exp(f) or f
end

-- ─────────────────────────────────────
function loris:inside(view, x, y)
	return x >= view.left and x <= view.right and y >= view.top and y <= view.bottom
end

-- ─────────────────────────────────────
function loris:bounds_inside(view, p)
	return p.time >= view.min_time
		and p.time <= view.max_time
		and p.frequency >= view.min_frequency
		and p.frequency <= view.max_frequency
end

-- ─────────────────────────────────────
-- Liang-Barsky style segment clipping in time/frequency coordinates.
function loris:clip_axis(a, b, lo, hi, first, last)
	if a == b then
		if a >= lo and a <= hi then
			return first, last
		end
		return nil
	end
	local u, v = (lo - a) / (b - a), (hi - a) / (b - a)
	first, last = math.max(first, math.min(u, v)), math.min(last, math.max(u, v))
	if first <= last then
		return first, last
	end
end

-- ─────────────────────────────────────
function loris:clip_segment(a, b, view)
	local u, v = self:clip_axis(a.time, b.time, view.min_time, view.max_time, 0, 1)
	if u then
		return self:clip_axis(a.frequency, b.frequency, view.min_frequency, view.max_frequency, u, v)
	end
end

-- ─────────────────────────────────────
function loris:configure_zoom(atoms, prefix)
	local a, b = self:interval(atoms, "zoom_" .. prefix)
	if not a then
		return
	end
	if a == b or a < 0 or (prefix == "freq" and self.axis == "log" and a <= 0) then
		return self:fail("Zoom bounds must be nonnegative and strictly increasing; log frequency must be positive")
	end
	local z = self:shallow(self.zoom)
	local key = prefix == "freq" and "frequency" or "time"
	z["min_" .. key], z["max_" .. key] = a, b
	self.zoom = z
	self:repaint()
end

-- ─────────────────────────────────────
function loris:amplitude_level(amplitude)
	local reference = self.reference_mode == "auto" and self.max_amplitude
		or self.reference_mode == "fixed" and self.fixed_amplitude
		or self.source_amplitude
	if reference <= 0 then
		reference = self.max_amplitude > 0 and self.max_amplitude or 1
	end
	local a = self:clamp(1 + (self:db(amplitude) - self:db(reference)) / self.range_db, 0, 1)
	return math.floor(a * (AMP_LEVELS - 1) + 0.5)
end

-- ─────────────────────────────────────
function loris:amplitude_style(g, level, selected, view)
	local a = (level / (AMP_LEVELS - 1)) ^ self.contrast
	local minimum = selected and 0.65 or 0.08
	g:set_color(theme.mix(view.background, view.trace_color, minimum + (1 - minimum) * a))
	return 0.8 + 1.4 * a + (selected and 0.4 or 0)
end

-- ╭─────────────────────────────────────╮
-- │      Hit testing and selection      │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:segment_distance(x, y, x1, y1, x2, y2)
	local dx, dy = x2 - x1, y2 - y1
	local len = dx * dx + dy * dy
	local u = len > 0 and self:clamp(((x - x1) * dx + (y - y1) * dy) / len, 0, 1) or 0
	local d2 = (x - x1 - u * dx) ^ 2 + (y - y1 - u * dy) ^ 2
	return d2, u
end

-- ─────────────────────────────────────
function loris:lower_bound(points, time)
	local lo, hi = 1, #points + 1
	while lo < hi do
		local mid = math.floor((lo + hi) / 2)
		if points[mid].time < time then
			lo = mid + 1
		else
			hi = mid
		end
	end
	return lo
end

-- ─────────────────────────────────────
function loris:nearest(x, y, view, point_only)
	local best, distance = nil, HIT_RADIUS ^ 2
	local t0 = self:data_position(view, x - HIT_RADIUS, y)
	local t1 = self:data_position(view, x + HIT_RADIUS, y)
	for i, track in ipairs(self.partials) do
		local bounds = self.bounds_cache[i]
		local p = track.breakpoints
		if self:is_visible(i) and bounds and bounds.max_time >= t0 and bounds.min_time <= t1 then
			local first = math.max(1, self:lower_bound(p, t0) - 1)
			local last = math.min(#p, self:lower_bound(p, t1))
			for j = first, last do
				local bp = p[j]
				if self:bounds_inside(view, bp) then
					local px, py = self:plot_position(view, bp.time, bp.frequency)
					local d = (px - x) ^ 2 + (py - y) ^ 2
					if d <= distance then
						distance = d
						best = { i = i, j = j, point = bp }
					end
				end
				if not point_only and j < #p then
					local nextp = p[j + 1]
					local u, v = self:clip_segment(bp, nextp, view)
					if u then
						local x1, y1 = self:plot_position(
							view,
							self:lerp(bp.time, nextp.time, u),
							self:lerp(bp.frequency, nextp.frequency, u)
						)
						local x2, y2 = self:plot_position(
							view,
							self:lerp(bp.time, nextp.time, v),
							self:lerp(bp.frequency, nextp.frequency, v)
						)
						local d, f = self:segment_distance(x, y, x1, y1, x2, y2)
						if d < distance then
							local q = self:lerp(u, v, f)
							distance = d
							best = { i = i, j = q < 0.5 and j or j + 1, point = self:interpolated_point(bp, nextp, q) }
						end
					end
				end
			end
		end
	end
	return best
end

-- ─────────────────────────────────────
function loris:point_in_polygon(x, y, polygon)
	local inside_polygon = false
	local j = #polygon
	for i = 1, #polygon do
		local a, b = polygon[i], polygon[j]
		if ((a.y > y) ~= (b.y > y)) and x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x then
			inside_polygon = not inside_polygon
		end
		j = i
	end
	return inside_polygon
end

-- ─────────────────────────────────────
function loris:select_rect(rect, view, mode)
	view = view or self:plot_view()
	mode = mode or self.mode
	local x1, x2 =
		self:clamp(math.min(rect.x1, rect.x2), view.left, view.right),
		self:clamp(math.max(rect.x1, rect.x2), view.left, view.right)
	local y1, y2 =
		self:clamp(math.min(rect.y1, rect.y2), view.top, view.bottom),
		self:clamp(math.max(rect.y1, rect.y2), view.top, view.bottom)
	if mode == "time" then
		y1, y2 = view.top, view.bottom
	end
	if mode == "frequency" then
		x1, x2 = view.left, view.right
	end
	local t0, f1 = self:data_position(view, x1, y1)
	local t1, f0 = self:data_position(view, x2, y2)
	local bounds = { min_time = t0, max_time = t1, min_frequency = f0, max_frequency = f1 }
	local whole = mode == "partial" or self.rect_scope == "partials"
	local chosen = {}
	for i, track in ipairs(self.partials) do
		if self:is_visible(i) then
			local mask, p = {}, track.breakpoints
			local first, last = math.max(1, self:lower_bound(p, t0) - 1), math.min(#p, self:lower_bound(p, t1))
			for j = first, last do
				if
					self:bounds_inside(bounds, p[j]) or (whole and j < #p and self:clip_segment(p[j], p[j + 1], bounds))
				then
					if whole then
						chosen[i] = self:full_ranges(track)
						break
					end
					mask[j] = true
				end
			end
			if not whole then
				chosen[i] = self:ranges_from_mask(mask, #p)
			end
		end
	end
	return chosen
end

-- ─────────────────────────────────────
function loris:select_lasso(polygon, view)
	return self:select_points(function(p)
		if not self:bounds_inside(view, p) then
			return false
		end
		local x, y = self:plot_position(view, p.time, p.frequency)
		return self:point_in_polygon(x, y, polygon)
	end, true)
end

-- ╭─────────────────────────────────────╮
-- │         Cursor and transport        │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:pitch_label(f)
	if f <= 0 then
		return "-"
	end
	local midi = 69 + 12 * math.log(f / 440, 2)
	local key = math.floor(midi + 0.5)
	local cents = math.floor((midi - key) * 100 + 0.5)
	return string.format("%s%d%+dc", NOTE_NAMES[key % 12 + 1], math.floor(key / 12) - 1, cents)
end

-- ─────────────────────────────────────
function loris:update_cursor(x, y, view)
	if not self:inside(view, x, y) then
		self.cursor = nil
		return
	end
	local t, f = self:data_position(view, x, y)
	self.cursor = { time = t, frequency = f, hit = self:nearest(x, y, view, false) }
	if self.cursor_output then
		self:emit_cursor()
	end
end

-- ─────────────────────────────────────
function loris:emit_cursor()
	local c = self.cursor
	if not c then
		return
	end
	local data = { time = c.time, frequency = c.frequency }
	if c.hit then
		local p = c.hit.point
		data.time = p.time
		data.frequency = p.frequency
		data.amplitude_db = math.max(-300, self:db(p.amplitude))
		data.phase = p.phase or 0
		data.bandwidth = p.bandwidth or 0
		data.label = self.partials[c.hit.i].label or c.hit.i
		data.breakpoint = c.hit.j
	end
	local dddd = bhack.dddd:new_from_table(self, data)
	dddd._loris = { cursor = true }
	dddd:output(1)
end

-- ─────────────────────────────────────
function loris:seek(x, view)
	local t = self:data_position(view, self:clamp(x, view.left, view.right), view.bottom)
	self:in_1_seek({ t })
end

-- ╭─────────────────────────────────────╮
-- │            Mouse editing            │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:append_draw_point(d, x, y)
	local v = d.view
	x, y = self:clamp(x, v.left, v.right), self:clamp(y, v.top, v.bottom)
	if d.last_x == x and d.last_y == y then
		return
	end
	local t, f = self:data_position(v, x, y)
	local amplitude = 10 ^ (self.draw_amplitude_db / 20)
	if self.draw_velocity and d.last_x then
		-- Mouse event displacement proxy (not an absolute physical velocity).
		local distance = math.sqrt((x - d.last_x) ^ 2 + (y - d.last_y) ^ 2)
		amplitude = amplitude * self:clamp(distance / 8, 0.05, 2)
	end
	local p = { time = t, frequency = f, amplitude = amplitude, phase = 0, bandwidth = self.draw_bandwidth }
	-- Replace samples in the same horizontal pixel; allow drawing in either direction.
	local key = math.floor(x + 0.5)
	d.samples[key] = p
	d.last_x, d.last_y = x, y
	d.points = {}
	for _, q in pairs(d.samples) do
		d.points[#d.points + 1] = q
	end
	table.sort(d.points, function(a, b)
		return a.time < b.time
	end)
end

-- ─────────────────────────────────────
function loris:next_label()
	local n = 0
	for _, t in ipairs(self.partials) do
		if self:finite(t.label) then
			n = math.max(n, math.floor(t.label))
		end
	end
	return n + 1
end

-- ─────────────────────────────────────
function loris:edit_drag_point(p, first, mode, dt, df, semitones, factor, gain)
	if mode == "move" then
		p.time = p.time + dt
		p.frequency = p.frequency + df
	elseif mode == "frequency_shift" then
		p.frequency = p.frequency + df
	elseif mode == "time_shift" then
		p.time = p.time + dt
	elseif mode == "transpose" then
		p.frequency = p.frequency * 2 ^ (semitones / 12)
	elseif mode == "stretch" then
		p.time = first.time + (p.time - first.time) * factor
	elseif mode == "amplitude" then
		p.amplitude = p.amplitude * gain
	end
end

-- ─────────────────────────────────────
function loris:preview_edit(d, x, y)
	local v = d.view
	local t0, f0 = self:data_position(v, d.x, d.y)
	local t1, f1 = self:data_position(v, self:clamp(x, v.left, v.right), self:clamp(y, v.top, v.bottom))
	local dt, df = t1 - t0, f1 - f0
	local semitones = (f0 > 0 and f1 > 0) and 12 * math.log(f1 / f0, 2) or (d.y - y) / v.height * 24
	local factor = 2 ^ ((x - d.x) / math.max(1, v.width * 0.25))
	local gain = 10 ^ (((d.y - y) / v.height * 60) / 20)
	local mode = d.mode
	local moved = math.abs(x - d.x) + math.abs(y - d.y) > 0.5
	if not moved then
		d.candidate, d.error = nil, nil
		self.partials = d.base.partials
	else
		local out, err = self:transformed(d.base.partials, d.base.selected, function(p, _, _, _, first)
			self:edit_drag_point(p, first, mode, dt, df, semitones, factor, gain)
		end, mode ~= "amplitude")
		d.candidate, d.error = out, err
		self.partials = out or d.base.partials
	end
	self.selected = d.base.selected
	self:recalculate_bounds()
	self:repaint()
end

-- ╭─────────────────────────────────────╮
-- │          Rendering helpers          │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:tick_step(span, pixels, spacing)
	local raw = span / math.max(1, pixels / spacing)
	local base = 10 ^ math.floor(math.log(math.max(raw, 1e-300), 10))
	local v = raw / base
	return (v <= 1 and 1 or v <= 2 and 2 or v <= 5 and 5 or 10) * base
end

-- ─────────────────────────────────────
function loris:tick_text(v, step)
	if math.abs(v) >= 100000 or (step < 0.00001 and step > 0) then
		return string.format("%.3g", v)
	end
	local precision = self:clamp(-math.floor(math.log(math.max(step, 1e-12), 10) + 1e-9), 0, 8)
	if math.abs(v) < step * 1e-8 then
		v = 0
	end
	return string.format("%." .. precision .. "f", v)
end

-- ─────────────────────────────────────
function loris:line(g, x1, y1, x2, y2, width)
	local p = Path(x1, y1)
	p:line_to(x2, y2)
	g:stroke_path(p, width or 1)
end

-- ─────────────────────────────────────
function loris:draw_frequency_tick(g, v, f, label, grid_color, label_color)
	local _, y = self:plot_position(v, v.min_time, f)
	y = self:clamp(y, v.top, v.bottom)
	g:set_color(table.unpack(grid_color))
	self:line(g, v.left, y, v.right, y, 1)
	g:set_color(table.unpack(label_color))
	g:draw_text(label, 2, math.max(0, y - 5), v.left - 5, 9)
end

-- ─────────────────────────────────────
function loris:draw_grid(g, v)
	local grid_color = { theme.mix(v.background, v.trace_color, 0.1) }
	local label_color = { theme.mix(v.background, v.trace_color, 0.72) }
	local time_step = self:tick_step(v.time_span, v.width, 60)
	local start = math.ceil(v.min_time / time_step - 1e-9) * time_step
	local count = math.min(200, math.max(0, math.floor((v.max_time - start) / time_step + 1e-8) + 1))
	for i = 0, count - 1 do
		local t = start + i * time_step
		local x = self:plot_position(v, t, v.min_frequency)
		x = self:clamp(x, v.left, v.right)
		g:set_color(table.unpack(grid_color))
		self:line(g, x, v.top, x, v.bottom, 1)
		g:set_color(table.unpack(label_color))
		g:draw_text(self:tick_text(t, time_step), math.max(0, math.min(x - 18, v.right - 34)), v.bottom + 3, 42, 9)
	end
	if v.log then
		local prev_y = math.huge
		local a, b = math.floor(math.log(v.min_frequency, 10)), math.ceil(math.log(v.max_frequency, 10))
		for exp = a, math.min(b, a + 300) do
			for _, m in ipairs({ 1, 2, 5 }) do
				local f = m * 10 ^ exp
				if f >= v.min_frequency and f <= v.max_frequency then
					local _, y = self:plot_position(v, v.min_time, f)
					if math.abs(y - prev_y) >= 18 then
						self:draw_frequency_tick(g, v, f, string.format("%.4g", f), grid_color, label_color)
						prev_y = y
					end
				end
			end
		end
	else
		local step = self:tick_step(v.max_frequency - v.min_frequency, v.height, 35)
		local first = math.ceil(v.min_frequency / step - 1e-9) * step
		local n = math.min(200, math.max(0, math.floor((v.max_frequency - first) / step + 1e-8) + 1))
		for i = 0, n - 1 do
			local f = first + i * step
			self:draw_frequency_tick(g, v, f, self:tick_text(f, step), grid_color, label_color)
		end
	end
	g:set_color(theme.mix(v.background, v.trace_color, 0.4))
	self:line(g, v.left, v.top, v.left, v.bottom, 1)
	self:line(g, v.left, v.bottom, v.right, v.bottom, 1)
end

-- ─────────────────────────────────────
function loris:stroke_partial_path(g, path, level, overlay, view, last_x, last_y, pending_x, pending_y)
	if path then
		if pending_x and (pending_x ~= last_x or pending_y ~= last_y) then
			path:line_to(pending_x, pending_y)
		end
		g:stroke_path(path, self:amplitude_style(g, level, overlay, view))
	end
end

-- ─────────────────────────────────────
function loris:draw_partial(g, track, ranges, v, overlay)
	local points = track.breakpoints
	if #points == 0 then
		return
	end
	local path, level, last_x, last_y, pending_x, pending_y
	local first = math.max(1, self:lower_bound(points, v.min_time) - 1)
	local last = math.min(#points, self:lower_bound(points, v.max_time))
	for j = first, last - 1 do
		local a, b = points[j], points[j + 1]
		local chosen = not overlay or (self:selected_at(ranges, j) and self:selected_at(ranges, j + 1))
		local u, z
		if chosen then
			u, z = self:clip_segment(a, b, v)
		end
		if u then
			local amp = self:lerp(a.amplitude, b.amplitude, (u + z) * 0.5)
			local l = self:amplitude_level(amp)
			local x1, y1 = self:plot_position(v, self:lerp(a.time, b.time, u), self:lerp(a.frequency, b.frequency, u))
			local x2, y2 = self:plot_position(v, self:lerp(a.time, b.time, z), self:lerp(a.frequency, b.frequency, z))
			x1, y1, x2, y2 =
				self:clamp(x1, v.left, v.right),
				self:clamp(y1, v.top, v.bottom),
				self:clamp(x2, v.left, v.right),
				self:clamp(y2, v.top, v.bottom)
			if not path or l ~= level or u > 0 then
				self:stroke_partial_path(g, path, level, overlay, v, last_x, last_y, pending_x, pending_y)
				path, level = Path(x1, y1), l
				last_x, last_y = x1, y1
			end
			-- Coalesce subpixel vertices of equal intensity when zoomed out.
			pending_x, pending_y = x2, y2
			if overlay or self.dot_mode == "on" or math.abs(x2 - last_x) >= 0.7 or math.abs(y2 - last_y) >= 0.7 then
				path:line_to(x2, y2)
				last_x, last_y = x2, y2
			end
		end
		if not u or z < 1 then
			self:stroke_partial_path(g, path, level, overlay, v, last_x, last_y, pending_x, pending_y)
			path = nil
		end
	end
	self:stroke_partial_path(g, path, level, overlay, v, last_x, last_y, pending_x, pending_y)
	for j = first, last do
		local p = points[j]
		if self:bounds_inside(v, p) and (not overlay or self:selected_at(ranges, j)) then
			local singleton = overlay and not self:selected_at(ranges, j - 1) and not self:selected_at(ranges, j + 1)
			local show = self.dot_mode == "on" or #points == 1 or singleton
			if self.dot_mode == "auto" and not show then
				local prev = points[j - 1] and (p.time - points[j - 1].time) / v.time_span * v.width or math.huge
				local nextd = points[j + 1] and (points[j + 1].time - p.time) / v.time_span * v.width or math.huge
				show = math.min(prev, nextd) >= 8
			end
			if show then
				local x, y = self:plot_position(v, p.time, p.frequency)
				local thickness = self:amplitude_style(g, self:amplitude_level(p.amplitude), overlay, v)
				local r = math.max(1.2, thickness * 0.65)
				g:fill_ellipse(x - r, y - r, 2 * r, 2 * r)
			end
		end
	end
end

-- ─────────────────────────────────────
function loris:track_in_view(i, v)
	local b = self.bounds_cache[i]
	return b
		and b.max_time >= v.min_time
		and b.min_time <= v.max_time
		and b.max_frequency >= v.min_frequency
		and b.min_frequency <= v.max_frequency
end

-- ╭─────────────────────────────────────╮
-- │           Mouse callbacks           │
-- ╰─────────────────────────────────────╯

-- ─────────────────────────────────────
function loris:mouse_down(x, y)
	local view = self:plot_view()
	if not self:inside(view, x, y) then
		return
	end
	if self.drag then
		self:in_1_cancel()
	end
	local d = { mode = self.mode, view = view, x = x, y = y, base = self:snapshot() }
	self.drag = d
	if SELECTION_MODES[d.mode] then
		if d.mode == "lasso" then
			self.lasso = { { x = x, y = y } }
		else
			self.selection_rect = { x1 = x, y1 = y, x2 = x, y2 = y }
		end
	elseif d.mode == "scrub" then
		self:seek(x, view)
	elseif d.mode == "draw" then
		if self.current then
			self.drag = nil
			return self:fail("Finish receiving partials before drawing")
		end
		d.samples, d.points = {}, {}
		self:append_draw_point(d, x, y)
	elseif EDIT_MODES[d.mode] then
		if self.current then
			self.drag = nil
			return self:fail("Finish receiving partials before editing")
		end
		if not next(self.selected) then
			local hit = self:nearest(x, y, view, false)
			if hit then
				self:set_selection({ [hit.i] = self:full_ranges(self.partials[hit.i]) }, "replace")
				d.base = self:snapshot()
			end
		end
	end
	self:repaint(3)
end

-- ─────────────────────────────────────
function loris:mouse_drag(x, y)
	local d = self.drag
	if not d then
		return
	end
	x, y = self:clamp(x, d.view.left, d.view.right), self:clamp(y, d.view.top, d.view.bottom)
	if SELECTION_MODES[d.mode] then
		if d.mode == "lasso" then
			local last = self.lasso[#self.lasso]
			if (last.x - x) ^ 2 + (last.y - y) ^ 2 >= 4 then
				self.lasso[#self.lasso + 1] = { x = x, y = y }
			end
		elseif self.selection_rect then
			self.selection_rect.x2, self.selection_rect.y2 = x, y
		end
		self:repaint(3)
	elseif d.mode == "pan" then
		local v = d.view
		local dt = math.max(-v.min_time, (d.x - x) / v.width * v.time_span)
		local dy = (y - d.y) / v.height * (v.y1 - v.y0)
		local f0, f1
		if v.log then
			local factor = math.exp(self:clamp(dy, -50, 50))
			f0, f1 = v.min_frequency * factor, v.max_frequency * factor
		else
			dy = math.max(-v.min_frequency, dy)
			f0, f1 = v.min_frequency + dy, v.max_frequency + dy
		end
		self.zoom = { min_time = v.min_time + dt, max_time = v.max_time + dt, min_frequency = f0, max_frequency = f1 }
		self:repaint()
	elseif d.mode == "scrub" then
		self:seek(x, d.view)
	elseif d.mode == "draw" then
		self:append_draw_point(d, x, y)
		self:repaint(3)
	elseif EDIT_MODES[d.mode] then
		self:preview_edit(d, x, y)
	end
end

-- ─────────────────────────────────────
function loris:mouse_up(x, y)
	local d = self.drag
	if not d then
		return
	end
	x, y = self:clamp(x, d.view.left, d.view.right), self:clamp(y, d.view.top, d.view.bottom)
	self:mouse_drag(x, y)
	self.drag = nil
	if SELECTION_MODES[d.mode] then
		local sel = {}
		local click = math.abs(x - d.x) < 3 and math.abs(y - d.y) < 3 and (d.mode ~= "lasso" or #self.lasso < 3)
		if click or d.mode == "point" then
			local hit = self:nearest(x, y, d.view, d.mode == "point")
			if hit then
				sel[hit.i] = d.mode == "point" and { { first = hit.j, last = hit.j } }
					or self:full_ranges(self.partials[hit.i])
			end
		elseif d.mode == "lasso" then
			sel = self:select_lasso(self.lasso, d.view)
		elseif self.selection_rect then
			sel = self:select_rect(self.selection_rect, d.view, d.mode)
		end
		self:set_selection(sel)
	elseif EDIT_MODES[d.mode] then
		self.partials, self.selected = d.base.partials, d.base.selected
		if d.candidate then
			self:commit(d.candidate, d.base.selected, d.base)
		else
			self:recalculate_bounds()
			self:repaint()
			if d.error then
				self:fail(d.error)
			end
		end
	elseif d.mode == "draw" then
		if #d.points > 0 then
			local track = { label = self:next_label(), breakpoints = d.points }
			self:rephase(track)
			if self:valid_track(track) then
				local out = self:shallow(self.partials)
				out[#out + 1] = track
				self:commit(out, { [#out] = self:full_ranges(track) }, d.base, true)
			else
				self:fail("Invalid drawn partial")
			end
		end
	end
	self.selection_rect, self.lasso = nil, nil
	local view = self:plot_view()
	self:update_cursor(x, y, view)
	if view.min_time ~= d.view.min_time or view.max_time ~= d.view.max_time then
		self:repaint()
	else
		self:repaint(3)
	end
end

-- ─────────────────────────────────────
function loris:mouse_move(x, y)
	self:update_cursor(x, y, self:plot_view())
	self:repaint(3)
end

-- ╭─────────────────────────────────────╮
-- │           Paint callbacks           │
-- ╰─────────────────────────────────────╯
-- ─────────────────────────────────────
function loris:paint(g)
	local v = self:plot_view()
	v.background = pd.bg_color()
	v.trace_color = pd.fg_color()
	g:set_color(table.unpack(v.background))
	g:fill_all()
	self:draw_grid(g, v)
	for i, track in ipairs(self.partials) do
		if self:is_visible(i) and self:track_in_view(i, v) then
			self:draw_partial(g, track, nil, v, false)
		end
	end
end

-- ─────────────────────────────────────
function loris:paint_layer_2(g)
	local v = self:plot_view()
	v.background = pd.bg_color()
	v.trace_color = self.selection_color
	g:set_color(table.unpack(v.background))
	g:fill_rect(1, 1, 1, 1)
	for i, ranges in pairs(self.selected) do
		local track = self.partials[i]
		if track and self:is_visible(i) and self:track_in_view(i, v) then
			self:draw_partial(g, track, ranges, v, true)
		end
	end
end

-- ─────────────────────────────────────
function loris:paint_layer_3(g)
	local background = pd.bg_color()
	local selection = self.selection_color
	g:set_color(table.unpack(background))
	g:fill_rect(2, 2, 1, 1)
	local v = self:plot_view()
	if self.playhead and self.playhead >= v.min_time and self.playhead <= v.max_time then
		local x = self:plot_position(v, self.playhead, v.min_frequency)
		g:set_color(table.unpack(self.playing and selection or pd.fg_color()))
		self:line(g, x, v.top, x, v.bottom, 1.5)
	end
	local rect = self.selection_rect
	if rect then
		local x1, x2 = math.min(rect.x1, rect.x2), math.max(rect.x1, rect.x2)
		local y1, y2 = math.min(rect.y1, rect.y2), math.max(rect.y1, rect.y2)
		if self.mode == "time" then
			y1, y2 = v.top, v.bottom
		end
		if self.mode == "frequency" then
			x1, x2 = v.left, v.right
		end
		g:set_color(table.unpack(selection))
		g:stroke_rect(x1, y1, math.max(1, x2 - x1), math.max(1, y2 - y1), 1)
	end
	if self.lasso and #self.lasso > 1 then
		local first = self.lasso[1]
		local path = Path(first.x, first.y)
		for j = 2, #self.lasso do
			path:line_to(self.lasso[j].x, self.lasso[j].y)
		end
		path:close()
		g:set_color(table.unpack(selection))
		g:stroke_path(path, 1)
	end
	local d = self.drag
	if d and d.mode == "draw" and #d.points > 0 then
		local p = d.points
		local x, y = self:plot_position(v, p[1].time, p[1].frequency)
		local path = Path(x, y)
		for j = 2, #p do
			path:line_to(self:plot_position(v, p[j].time, p[j].frequency))
		end
		g:set_color(table.unpack(selection))
		g:stroke_path(path, 1.5)
		if #p == 1 then
			g:fill_ellipse(x - 2, y - 2, 4, 4)
		end
	end
	if self.synthesizing then
		local x, y = v.left + 4, v.top + 4
		g:set_color(table.unpack(background))
		g:fill_rect(x, y, 84, 14)
		g:set_color(table.unpack(pd.fg_color()))
		g:draw_text("Synthesizing…", x + 3, y + 1, 78, 9)
	end
	if self.status then
		local w, h = self:get_size()
		local n, points = 0, 0
		for _, ranges in pairs(self.selected) do
			n = n + 1
			for _, r in ipairs(ranges) do
				points = points + r.last - r.first + 1
			end
		end
		-- Keep the status background inside the object's outline.
		local foreground = pd.fg_color()
		g:set_color(theme.mix(background, foreground, 0.08))
		g:fill_rect(1, h - 17, w - 2, 16)
		g:set_color(table.unpack(foreground))
		local s = string.format(
			"%s / %s | %d/%d partials | %d pts",
			self.mode,
			self.selection_mode,
			n,
			#self.partials,
			points
		)
		local c = self.cursor
		if c and not d then
			if c.hit then
				local p = c.hit.point
				s = string.format(
					"%.3fs  %.1fHz  %s  %.1fdB  bw %.3f  #%s",
					p.time,
					p.frequency,
					self:pitch_label(p.frequency),
					math.max(-300, self:db(p.amplitude)),
					p.bandwidth or 0,
					tostring(self.partials[c.hit.i].label or c.hit.i)
				)
			else
				s = string.format(
					"%.3fs  %.1fHz  %s | %s",
					c.time,
					c.frequency,
					self:pitch_label(c.frequency),
					self.mode
				)
			end
		elseif d and d.error then
			s = d.error
		end
		if self.playhead then
			s = string.format("%.3fs  %g×  |  %s", self.playhead, self.speed, s)
		end
		g:draw_text(s, 2, h - 16, w - 8, 9)
	end
end
