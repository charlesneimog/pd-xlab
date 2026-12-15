local stream = {}

function stream.send(object, outlet, partials, settings)
	object:outlet(outlet, "begin", {})
	if type(settings) == "table" then
		object:outlet(outlet, "_prepare", settings)
	end
	for _, partial in ipairs(partials) do
		object:outlet(outlet, "partial", { partial.label or 0 })
		local points = {}
		for _, bp in ipairs(partial.breakpoints) do
			points[#points + 1] = bp.time
			points[#points + 1] = bp.frequency
			points[#points + 1] = bp.amplitude
			points[#points + 1] = bp.phase or 0
			points[#points + 1] = bp.bandwidth or 0
		end
		if #points > 0 then
			object:outlet(outlet, "points", points)
		end
	end
	object:outlet(outlet, "finish", {})
end

return stream
