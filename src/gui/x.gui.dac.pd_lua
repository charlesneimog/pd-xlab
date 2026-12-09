local dac = pd.Class:new():register("x.gui.dac")

local svg = [[
<svg xmlns="http://www.w3.org/2000/svg"
     width="%d" height="%d" viewBox="0 0 75 75">
    <path
        d="M18 21.5 H4.5 V53.5 H18
           L46.5 70.5 V4.5 L18 21.5 V53.5"
        fill="none"
        stroke="%s"
        stroke-width="6"
        stroke-linejoin="round"
        stroke-linecap="round"/>
    <path
        d="M56.5 29.5 Q62.5 37.5 56.5 45.5"
        fill="none"
        stroke="%s"
        stroke-width="6"
        stroke-linecap="round"/>
    <path
        d="M64.5 20 Q76.5 37.5 64.5 55"
        fill="none"
        stroke="%s"
        stroke-width="6"
        stroke-linecap="round"/>
</svg>
]]

-- ─────────────────────────────────────
function dac:initialize(_, args)
	self.inlets = 0
	self.outlets = 0

	self.size = tonumber(args and args[1]) or 25
	self.active = false
	self:set_size(self.size, self.size)
	self.receive_on = pd.Receive:new():register(self, "pd-dsp-started", "dsp_on")
	self.receive_off = pd.Receive:new():register(self, "pd-dsp-stopped", "dsp_off")

	return true
end

-- ─────────────────────────────────────
function dac:dsp_on()
	self.active = true
	self:repaint()
end

-- ─────────────────────────────────────
function dac:dsp_off()
	self.active = false
	self:repaint()
end

-- ─────────────────────────────────────
function dac:finalize()
	self.receive_on:destruct()
	self.receive_off:destruct()
end

-- ─────────────────────────────────────
function dac:mouse_down()
	pd.send("pd", "dsp", { self.active and 0 or 1 })
end

-- ─────────────────────────────────────
function dac:paint(g)
	g:set_color(table.unpack(pd.bg_color()))
	g:fill_all()
	local rgb = self.active and pd.sel_color() or pd.fg_color()
	local color = string.format("#%02X%02X%02X", table.unpack(rgb))
	local image = string.format(svg, self.size - 4, self.size - 4, color, color, color)
	g:draw_svg(image, 2, 2)
end
