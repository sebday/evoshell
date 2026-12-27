-- Layer rules for evoshell native Blood surfaces.

hl.layer_rule({
	match = {
		namespace = "^(evo-menu|evo-clipboard|evo-runner|evo-overlay-scrim|evodesk-anchor|evo-notifications|evo-osd|evo-polkit)$",
	},
	no_anim = true,
	animation = "none",
})
hl.layer_rule({ match = { namespace = "evo-notifications" }, blur = true, ignore_alpha = 0.5 })
