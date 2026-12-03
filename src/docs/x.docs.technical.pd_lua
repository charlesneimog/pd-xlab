local technical = pd.Class:new():register("x.docs.technical")
local doc = require("xlab_doc")

-- ─────────────────────────────────────
function technical:initialize(_, args)
    return doc.initialize(self, args, "Technical Notes", "technical_notes", doc.technical)
end

-- ─────────────────────────────────────
function technical:paint(g)
    doc.paint(self, g)
end
