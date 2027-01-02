-- Layer rules for evoshell native Blood surfaces.

hl.layer_rule({ match = { namespace = "evo-bar" }, no_anim = true, animation = "none", blur = true, ignore_alpha = 0.5 })
hl.layer_rule({
	match = {
		namespace = "^(evo-bar-preview|evo-popout-scrim|evo-win-popout|evo-power|evo-power-scrim|evo-polkit|evo-polkit-scrim|evo-themes|evo-themes-scrim|evo-runner|evo-runner-scrim|evo-wipe|evo-notifications)$",
	},
	no_anim = true,
	animation = "none",
})
hl.layer_rule({ match = { namespace = "evo-notifications" }, blur = true, ignore_alpha = 0.5 })
