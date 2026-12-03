local doc = {}
local json_ok, json = pcall(require, "dkjson")

local directory = debug.getinfo(1, "S").source:match("^@(.+[/\\])") or "./"

-- ─────────────────────────────────────
function doc.load(self, object, allow_unknown)
    if type(object) ~= "string" then
        self:error("[xlab docs] Object name required")
        return nil
    end

    if not json_ok then
        self:error("[xlab docs] dkjson.lua is required")
        return nil
    end

    local file = io.open(directory .. "objects.json", "r")
    if not file then
        self:error("[xlab docs] Could not open objects.json")
        return nil
    end

    local content = file:read("*a")
    file:close()

    local objects, _, err = json.decode(content)
    if err or type(objects) ~= "table" then
        self:error("[xlab docs] Invalid JSON: " .. tostring(err))
        return nil
    end

    if type(objects[object]) ~= "table" then
        if not allow_unknown then
            self:error("[xlab docs] Unknown object: " .. object)
        end
        return nil
    end

    return objects[object]
end

-- ─────────────────────────────────────
local function length(text)
    return utf8.len(text) or #text
end

-- ─────────────────────────────────────
local function wrap(text, width, font_size)
    local limit = math.max(1, math.floor(width / (font_size * 0.68)))
    local lines = {}
    text = tostring(text or "")

    if text == "" then
        return lines
    end

    for paragraph in (text .. "\n"):gmatch("(.-)\n") do
        local line = ""

        for token in paragraph:gmatch("%S+") do
    local word = token

    while length(word) > limit do
        if line ~= "" then
            lines[#lines + 1] = line
            line = ""
        end

        local cut = utf8.offset(word, limit + 1) or (#word + 1)
        lines[#lines + 1] = word:sub(1, cut - 1)
        word = word:sub(cut)
    end

    if word ~= "" then
        if line ~= "" and length(line) + length(word) + 1 > limit then
            lines[#lines + 1] = line
            line = word
        else
            line = line == "" and word or line .. " " .. word
        end
    end
end

        if line ~= "" then
            lines[#lines + 1] = line
        end
    end

    return lines
end

-- ─────────────────────────────────────
function doc.port(kind, value, index)
    if type(value) == "string" then
        return kind .. " " .. index, value
    end

    local title = kind .. " " .. index
    if value.type then
        title = title .. " : " .. tostring(value.type)
    end

    return title, value.description or ""
end

-- ─────────────────────────────────────
function doc.technical(value)
    if type(value) == "string" then
        return "", value, true
    end

    return value.title or "", value.description or "", true
end

-- ─────────────────────────────────────
function doc.reference(value)
    if type(value) == "string" then
        return "", value, false
    end

    local authors = value.authors or value.author or ""
    if type(authors) == "table" then
        authors = table.concat(authors, ", ")
    end

    local title = tostring(authors)

    if value.year then
        title = title == "" and tostring(value.year)
            or title .. " (" .. tostring(value.year) .. ")"
    end

    local lines = {}
    for _, field in ipairs({ "title", "description", "doi", "url" }) do
        if value[field] then
            local text = tostring(value[field])
            if field == "doi" then
                text = "DOI: " .. text
            end
            lines[#lines + 1] = text
        end
    end

    return title, table.concat(lines, "\n"), false
end

-- ─────────────────────────────────────
function doc.initialize(self, args, title, field, formatter)
    self.inlets = 0
    self.outlets = 0

    args = args or {}
    local data = doc.load(self, args[1])

    if not data then
        return false
    end

    self.title = title
    self.width = math.max(120, math.floor(tonumber(args[2]) or 420))
    self.rows = {}

    local items = (type(field) == "function" and field(data) or data[field]) or {}
    if type(items) ~= "table" then
        self:error("[xlab docs] Invalid documentation for " .. title)
        return false
    end

    local h = 29

    for index, value in ipairs(items) do
        if type(value) ~= "string" and type(value) ~= "table" then
            self:error("[xlab docs] Invalid entry in " .. title)
            return false
        end

        local heading, description, bullet = formatter(value, index)
        local x = bullet and 21 or 10
        local row = {
            heading = wrap(heading, self.width - x - 10, 12),
            description = wrap(description, self.width - x - 10, 11),
            bullet = bullet,
            x = x,
        }

        if #row.heading + #row.description > 0 then
            h = h + #row.heading * 15 + #row.description * 14 + 9
            self.rows[#self.rows + 1] = row
        end
    end

    if #self.rows == 0 then
        h = h + 18
    end

    self:set_size(self.width, h)
    return true
end

-- ─────────────────────────────────────
function doc.paint(self, g)
    local w, h = self:get_size()

    g:set_color(255, 255, 255)
    g:fill_rect(0, 0, w, h)

    g:set_color(101, 79, 240)
    g:draw_text(self.title, 10, 4, w - 20, 14)
    g:fill_rect(0, 23, w, 1)

    local y = 29

    if #self.rows == 0 then
        g:set_color(85, 85, 85)
        g:draw_text("No entries documented.", 10, y, w - 20, 11)
        return
    end

    for i, row in ipairs(self.rows) do
        g:set_color(101, 79, 240)

        if row.bullet then
            g:fill_rect(10, y + 5, 4, 4)
        end

        for _, line in ipairs(row.heading) do
            g:draw_text(line, row.x, y, w - row.x - 10, 12)
            y = y + 15
        end

        g:set_color(0, 0, 0)

        for _, line in ipairs(row.description) do
            g:draw_text(line, row.x, y, w - row.x - 10, 11)
            y = y + 14
        end

        if i < #self.rows then
            g:set_color(220, 220, 220)
            g:fill_rect(10, y + 3, w - 20, 1)
        end

        y = y + 9
    end
end

return doc
