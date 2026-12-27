-- Layer rules for evoshell native Blood surfaces.

hl.layer_rule({ match = { namespace = "evo-bar" }, no_anim = true, animation = "none", blur = true, ignore_alpha = 0.5 })
hl.layer_rule({ match = { namespace = "evo-popout" }, no_anim = true, animation = "none", blur = true, ignore_alpha = 0.5 })
hl.layer_rule({ match = { namespace = "evo-popout-dismiss" }, no_anim = true, animation = "none" })
hl.layer_rule({ match = { namespace = "evo-drop-preview" }, no_anim = true, animation = "none" })
hl.layer_rule({
	match = {
		namespace = "^(evo-menu|evo-clipboard|evo-runner|evo-panels-power|evo-overlay-scrim|evodesk-anchor|evo-notifications|evo-osd|evo-polkit|evo-bar-drag|evo-bar-tooltip)$",
	},
	no_anim = true,
	animation = "none",
})
hl.layer_rule({ match = { namespace = "evo-notifications" }, blur = true, ignore_alpha = 0.5 })
