local references = pd.Class:new():register("x.docs.references")
local doc = require("xlab_doc")

-- ─────────────────────────────────────
function references:initialize(_, args)
    return doc.initialize(self, args, "References", "references", doc.reference)
end

-- ─────────────────────────────────────
function references:paint(g)
    doc.paint(self, g)
end
