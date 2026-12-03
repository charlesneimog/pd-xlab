local inlets = pd.Class:new():register("x.docs.inlets")
local doc = require("xlab_doc")

-- ─────────────────────────────────────
function inlets:initialize(_, args)
    return doc.initialize(self, args, "Inlets", "inlets", function(value, index)
        return doc.port("Inlet", value, index)
    end)
end

-- ─────────────────────────────────────
function inlets:paint(g)
    doc.paint(self, g)
end
