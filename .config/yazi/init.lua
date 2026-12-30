--- @since 26.9.1

-- When Yazi is fullscreen / wide (>= 180 cols), tighten the parent + current columns
-- to [2, 5, 8] (~13% / 33% / 53%) so the preview pane gets generous breathing room,
-- while still respecting manual mouse rail drags and keeping [1, 4, 3] on smaller panes.
local orig_layout = Tab.layout
function Tab:layout()
	local r = rt.mgr.ratio
	if self._area.w >= 180 and r[1] == 1 and r[2] == 4 and r[3] == 3 then
		self._chunks = ui.Layout()
			:direction(ui.Layout.HORIZONTAL)
			:constraints({
				ui.Constraint.Ratio(2, 15),
				ui.Constraint.Ratio(5, 15),
				ui.Constraint.Ratio(8, 15),
			})
			:split(self._area)
	else
		orig_layout(self)
	end
end
