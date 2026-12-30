-- Layer rules for evoshell native Blood surfaces.

hl.layer_rule({ match = { namespace = "evo-bar" }, no_anim = true, animation = "none", blur = true, ignore_alpha = 0.5 })
hl.layer_rule({
	match = {
		namespace = "^(evo-menu|evo-clipboard|evo-runner|evo-panels-power|evo-overlay-scrim|evo-popout-scrim|evo-win-popout|evo-themes|evo-themes-scrim|evo-wipe|evo-notifications|evo-osd)$",
	},
	no_anim = true,
	animation = "none",
})
hl.layer_rule({ match = { namespace = "evo-notifications" }, blur = true, ignore_alpha = 0.5 })
