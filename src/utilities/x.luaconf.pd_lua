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
local function is_newer_version(version)
	local major, minor, patch = version:match("^v?(%d+)%.(%d+)%.(%d+)$")

	major = tonumber(major)
	minor = tonumber(minor)
	patch = tonumber(patch)

	local current_major = tonumber(os.getenv("XLAB_VERSION_MAJOR"))
	local current_minor = tonumber(os.getenv("XLAB_VERSION_MINOR"))
	local current_patch = tonumber(os.getenv("XLAB_VERSION_PATCH"))

	if not (major and minor and patch and current_major and current_minor and current_patch) then
		return false
	end

	if major ~= current_major then
		return major > current_major
	end

	if minor ~= current_minor then
		return minor > current_minor
	end

	return patch > current_patch
end

-- ─────────────────────────────────────
-- Check Latest Version (asynchronous)
local function latest_version()
	local url = "https://api.github.com/repos/charlesneimog/pd-xlab/releases/latest"
	local osname = get_os()

	local objdir = luaconf._loadpath:gsub("[/\\]+$", "")
	local cache = objdir .. "/pd-xlab-version.json"

	local file = io.open(cache, "r")
	if file then
		local response = file:read("*a")
		file:close()
		local version = response:match('"tag_name"%s*:%s*"([^"]+)"')

		pd.post(version)
		if version and is_newer_version(version) then
			pd.error("[xlab] New version available: " .. version)
			pd.error("[xlab] Update via Deken.")
		end
	end

	local command

	if osname == "windows" then
		command = string.format('start "" /b curl.exe -fsSL --max-time 5 -o "%s" "%s" >NUL 2>&1', cache, url)
	elseif osname == "darwin" then
		command = string.format('/usr/bin/curl -fsSL --max-time 5 -o "%s" "%s" >/dev/null 2>&1 &', cache, url)
	elseif osname == "linux" then
		command = string.format(
			'(curl -fsSL --max-time 5 -o "%s" "%s" || wget -q -T 5 -t 1 -O "%s" "%s") >/dev/null 2>&1 &',
			cache,
			url,
			cache,
			url
		)
	end

	if command then
		os.execute(command)
	end
end

-- ─────────────────────────────────────
latest_version()
