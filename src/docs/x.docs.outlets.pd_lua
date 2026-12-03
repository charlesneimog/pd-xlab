local outlets = pd.Class:new():register("x.docs.outlets")
local doc = require("xlab_doc")

-- ─────────────────────────────────────
function outlets:initialize(_, args)
    return doc.initialize(self, args, "Outlets", "outlets", function(value, index)
        return doc.port("Outlet", value, index)
    end)
end

-- ─────────────────────────────────────
function outlets:paint(g)
    doc.paint(self, g)
end
