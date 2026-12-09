local theme = {}

function theme.mix(background, foreground, amount)
	return math.floor(background[1] + (foreground[1] - background[1]) * amount + 0.5),
		math.floor(background[2] + (foreground[2] - background[2]) * amount + 0.5),
		math.floor(background[3] + (foreground[3] - background[3]) * amount + 0.5)
end

function theme.series_color(colors, index)
	local slot = index % #colors + 1
	local next_slot = slot % #colors + 1
	-- Start with the palette colors, then vary the blends for additional series.
	local cycle = math.floor(index / #colors)
	local amount = (cycle * 0.61803398875) % 1
	return { theme.mix(colors[slot], colors[next_slot], amount) }
end

return theme
