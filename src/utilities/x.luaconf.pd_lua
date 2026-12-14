local luaconf = pd.Class:new():register("x.luaconf")
local dir = luaconf._loadpath:gsub("[/\\]+$", "")
local paths = dir .. "/?.lua;" .. dir .. "/?/init.lua;"

-- ─────────────────────────────────────
local function add_path(current)
	if not current:find(paths, 1, true) then
		return paths .. current
	end

	return current
end

-- ─────────────────────────────────────
package.path = add_path(package.path)
if pd._packagepath then
	pd._packagepath = add_path(pd._packagepath)
end

-- ─────────────────────────────────────
local function execute(command)
	local pipe = io.popen(command, "r")
	if not pipe then
		return nil
	end

	local result = pipe:read("*a")
	local ok = pipe:close()
	if ok then
		return result
	end
	return nil
end

-- ─────────────────────────────────────
local function get_os()
	if package.config:sub(1, 1) == "\\" then
		return "windows"
	end
	local osname = execute("uname -s")
	if osname then
		return osname:lower():match("%S+")
	end
end

-- ─────────────────────────────────────
-- Check Latest Version
local function latest_version()
	local url = "https://api.github.com/repos/charlesneimog/pd-xlab/releases/latest"
	local osname = get_os()
	local response
	if osname == "windows" then
		response = execute('curl.exe -fsSL --max-time 5 "' .. url .. '" 2>NUL')
	elseif osname == "darwin" then
		response = execute('/usr/bin/curl -fsSL --max-time 5 "' .. url .. '" 2>/dev/null')
	elseif osname == "linux" then
		response = execute('curl -fsSL --max-time 5 "' .. url .. '" 2>/dev/null')
			or execute('wget -qO- -T 5 -t 1 "' .. url .. '" 2>/dev/null')
	end

	if response then
		return response:match('"tag_name"%s*:%s*"([^"]+)"')
	end

	return nil
end

-- ─────────────────────────────────────
local version = latest_version()
if version then
	pd.post("[xlab] Latest version: " .. version)
end
