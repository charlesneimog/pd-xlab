local luaconf = pd.Class:new():register("x.luaconf")
local dir = luaconf._loadpath:gsub("[/\\]+$", "")
local paths = dir .. "/?.lua;" .. dir .. "/?/init.lua;"

local function add_path(current)
	if not current:find(paths, 1, true) then
		return paths .. current
	end

	return current
end

package.path = add_path(package.path)
if pd._packagepath then
	pd._packagepath = add_path(pd._packagepath)
end
