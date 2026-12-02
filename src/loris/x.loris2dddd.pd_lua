local b_partials = pd.Class:new():register("x.loris2dddd")
local bhack = require("bhack")

-- ─────────────────────────────────────
function b_partials:initialize(name, args)
    self.inlets = 1
    self.outlets = 1

    self.partials = nil
    self.current_partial = nil

    return true
end

-- ─────────────────────────────────────
function b_partials:in_1_begin()
    self.partials = {}
    self.current_partial = nil
end

-- ─────────────────────────────────────
function b_partials:in_1_partial(atoms)
    if not self.partials then
        return
    end

    local partial = {
        label = atoms[1] or 0,
        breakpoints = {},
    }

    self.partials[#self.partials + 1] = partial
    self.current_partial = partial
end

-- ─────────────────────────────────────
function b_partials:in_1_points(atoms)
    if not self.current_partial then
        return
    end

    if #atoms % 5 ~= 0 then
        self:bhack_error("Invalid breakpoint data")
        return
    end

    local breakpoints = self.current_partial.breakpoints

    for i = 1, #atoms, 5 do
        breakpoints[#breakpoints + 1] = {
            time = atoms[i],
            frequency = atoms[i + 1],
            amplitude = atoms[i + 2],
            phase = atoms[i + 3],
            bandwidth = atoms[i + 4],
        }
    end
end

-- ─────────────────────────────────────
function b_partials:in_1_finish()
    if not self.partials then
        return
    end

    local partials = self.partials

    self.partials = nil
    self.current_partial = nil

    local dddd = bhack.dddd:new_from_table(self, partials)
    dddd:output(1)
end

-- ─────────────────────────────────────
function b_partials:in_1_clear()
    self.partials = nil
    self.current_partial = nil
end

-- ─────────────────────────────────────
function b_partials:in_1_reload()
    self:dofilex(self._scriptname)
    self:initialize()
end
