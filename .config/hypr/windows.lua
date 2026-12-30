local window_mode = require("mode").window_mode

if window_mode then
	-- Float ordinary windows; hybrid placement then maximizes or half-tiles them.
	hl.window_rule({
		name = "elena-default-float",
		match = {
			class = "^.+$",
		},
		float = true,
		center = true,
		size = { "monitor_w * 0.78", "monitor_h * 0.80" },
	})

	hl.window_rule({
		name = "elena-brave-size",
		match = {
			class = "^brave-browser$",
		},
		float = true,
		center = true,
		size = { "monitor_w * 0.90", "monitor_h * 0.86" },
	})
end

hl.window_rule({
	name = "tag-floating-window-class",
	match = {
		class = "(TUI.float|floating-window)",
	},
	tag = "+floating-window",
})

-- Brave --app windows are named from the URL (brave-example.com__-Default).
-- Tag them as they map so the floating-window rules float, center, and size them.
-- A tag added after open does not re-run those rules.
hl.window_rule({
	name = "tag-floating-window-brave-app",
	match = {
		class = "^brave-.+__.+$",
	},
	tag = "+floating-window",
})

hl.window_rule({
	name = "tag-floating-window-title-signin",
	match = { title = "^(.*Sign in.*)" },
	tag = "+floating-window",
})

hl.window_rule({
	name = "tag-floating-window-title-dialogs",
	match = {
		title = "^(Rename.*|Open.*Files?|Save.*Files?|Save.*As|.*wants to save.*|.*wants to open.*|Export Image.*|Select.*)",
	},
	tag = "+floating-window",
})

hl.window_rule({
	name = "floating-window-float",
	match = { tag = "floating-window" },
	float = true,
})

hl.window_rule({
	name = "floating-window-center",
	match = { tag = "floating-window" },
	center = true,
})

hl.window_rule({
	name = "floating-window-size",
	match = { tag = "floating-window" },
	size = { 1600, 900 },
})

hl.window_rule({
	name = "file-dialog-size",
	match = {
		title = "^(Open.*|Save.*|.*wants to save.*|.*wants to open.*)",
	},
	float = true,
	center = true,
	size = { "monitor_w * 0.5", "monitor_h * 0.5" },
	max_size = { "monitor_w * 0.5", "monitor_h * 0.5" },
})

hl.window_rule({
	name = "rename-window-size",
	match = {
		tag = "floating-window",
		title = "^Rename.*",
	},
	size = { 450, 150 },
	move = { "cursor_x-192", "cursor_y-75" },
})

hl.window_rule({
	name = "tag-main-window",
	match = { class = "^(TUI.main)$" },
	tag = "+main-window",
})

hl.window_rule({
	name = "main-window-float",
	match = { tag = "main-window" },
	float = true,
})

hl.window_rule({
	name = "main-window-center",
	match = { tag = "main-window" },
	center = true,
})

hl.window_rule({
	name = "main-window-size",
	match = { tag = "main-window" },
	size = { 1600, 900 },
})

-- Terminal popout geometry in Ghostty at 13pt CaskaydiaMono (10px/col, 20px/row + 32px frame padding = 0px slack).
local function tui_cols_w(cols)
	return cols * 10 + 32
end

local function tui_rows_h(rows)
	return rows * 20 + 32
end

local TUI_POPOUT_W = tui_cols_w(50)      -- 50 cols (532px)
local TUI_POPOUT_W_40 = tui_cols_w(40)   -- 40 cols (432px)

local function shell_bar_is_top()
	local home = os.getenv("HOME") or ""
	local f = io.open(home .. "/.config/evoshell/shell.json", "r")
	if not f then
		return false
	end
	local content = f:read("*a") or ""
	f:close()
	local bar_block = content:match('"bar"%s*:%s*(%b{})')
	if not bar_block then
		return false
	end
	local inner = bar_block:sub(2, -2):gsub("%b[]", ""):gsub("%b{}", "")
	return inner:match('"position"%s*:%s*"top"') ~= nil
end

local POPOUT_MOVE_X = "min(max(cursor_x - window_w * 0.5, 12), monitor_w - window_w - 12)"
local POPOUT_MOVE_Y = shell_bar_is_top() and "44" or "monitor_h - window_h - 44"

local EVOPANEL_POPOUT_SPECS = {
	{ slug = "github", title = "GitHub", size = { TUI_POPOUT_W_40, tui_rows_h(9) } },
	{ slug = "evosync", title = "EvoSync", size = { TUI_POPOUT_W_40, tui_rows_h(8) } },
	{ slug = "watch", title = "Watch", size = { TUI_POPOUT_W_40, tui_rows_h(16) } },
	{ slug = "secmon", title = "Security", size = { TUI_POPOUT_W, tui_rows_h(20) } },
	{ slug = "network", title = "Network", size = { TUI_POPOUT_W_40, tui_rows_h(9) } },
	{ slug = "wifi", title = "Wi-Fi", size = { TUI_POPOUT_W_40, tui_rows_h(18) } },
	{ slug = "bluetooth", title = "Bluetooth", size = { TUI_POPOUT_W_40, tui_rows_h(4) } },
	{ slug = "audio", title = "Volume", size = { TUI_POPOUT_W_40, tui_rows_h(7) } },
	{ slug = "nowplaying", title = "Now Playing", size = { TUI_POPOUT_W_40, tui_rows_h(20) } },
	{ slug = "battery", title = "Battery", size = { TUI_POPOUT_W_40, tui_rows_h(17) } },
	{ slug = "btc", title = "BTC", size = { TUI_POPOUT_W_40, tui_rows_h(20) } },
	{ slug = "spcx", title = "SPCX", size = { TUI_POPOUT_W_40, tui_rows_h(20) } },
	{ slug = "weather", title = "Weather", size = { TUI_POPOUT_W_40, tui_rows_h(28) } },
	{ slug = "calendar", title = "Calendar", size = { TUI_POPOUT_W_40, tui_rows_h(19) } },
}

local has_hyprbars = window_mode and hl.plugin ~= nil and hl.plugin.hyprbars ~= nil

local function popout_window_rule(rule)
	rule.opacity = rule.opacity or "1 override 1 override"
	if has_hyprbars then
		rule["hyprbars:no_bar"] = true
	end
	hl.window_rule(rule)
end

for _, spec in ipairs(EVOPANEL_POPOUT_SPECS) do
	popout_window_rule({
		name = "evopanel-tui-popout-" .. spec.slug,
		match = {
			class = "^(com\\.mitchellh\\.ghostty|evo\\.panel)$",
			title = "^" .. spec.title .. "$",
		},
		float = true,
		no_anim = true,
		size = spec.size,
		move = { POPOUT_MOVE_X, POPOUT_MOVE_Y },
	})
end

popout_window_rule({
	name = "evopanel-polkit-tui",
	match = {
		class = "^(com\\.mitchellh\\.ghostty|evo\\.panel)$",
		title = "^Authenticate$",
	},
	float = true,
	center = true,
	pin = true,
	no_anim = true,
	size = { TUI_POPOUT_W_40, tui_rows_h(8) },
})

popout_window_rule({
	name = "evopanel-power-tui",
	match = {
		class = "^(com\\.mitchellh\\.ghostty|evo\\.panel)$",
		title = "^Power$",
	},
	float = true,
	center = true,
	pin = true,
	no_anim = true,
	size = { tui_cols_w(32), tui_rows_h(7) },
})

popout_window_rule({
	name = "evorun-tui",
	match = {
		class = "^(com\\.mitchellh\\.ghostty|evo\\.run)$",
		title = "^Runner$",
	},
	float = true,
	center = true,
	no_anim = true,
	size = { tui_cols_w(56), tui_rows_h(20) },
})

hl.window_rule({
	name = "opacity-media-players",
	match = { class = "^(mpv|imv|imv-dir)$" },
	opacity = "1 override 1 override",
})

hl.window_rule({
	name = "dashboard-no-initial-focus",
	match = {
		class = "^(com\\.mitchellh\\.ghostty|evo\\.player|evo\\.dash|evo\\.dashw|evo\\.top)$",
		title = "^(Dashboard|Work|Evoplayer|Evotop)$",
	},
	no_initial_focus = true,
})

if not window_mode then
	hl.window_rule({
		name = "dashboard-workspace-10",
		match = {
			class = "^(com\\.mitchellh\\.ghostty|evo\\.top|evo\\.dash|evo\\.dashw|evo\\.player)$",
			title = "^(Dashboard|Work|Evoplayer|Evotop)$",
		},
		workspace = "10 silent",
		no_initial_focus = true,
	})
end

local function window_size(win)
	if not win then
		return 0, 0
	end
	local w = win.width or (win.size and (win.size.x or win.size.w)) or 0
	local h = win.height or (win.size and (win.size.y or win.size.h)) or 0
	return w, h
end

local function is_btop_window(win)
	if not win then
		return false
	end
	local class = win.class or ""
	local title = win.title or ""
	if title:match("^btop") == nil then
		return false
	end
	return class == "TUI.tiled" or class == "com.mitchellh.ghostty"
end

local function is_preserved_tui(win)
	local class = win and win.class or ""
	if class:match("^TUI%.") then
		return true
	end
	return is_btop_window(win)
end

local function is_brave_window(win)
	if not win or not win.class then
		return false
	end
	local class = win.class
	return class == "brave-browser" or class:match("^brave%-.-__") ~= nil
end

local function is_brave_notification_popup(win)
	if is_preserved_tui(win) or not is_brave_window(win) then
		return false
	end
	local class = win.class
	local w, h = window_size(win)
	if w <= 0 or h <= 0 then
		return false
	end

	if class == "brave-browser" and w <= 900 and h <= 500 then
		return true
	end

	if class:match("^brave%-.-__") and w <= 700 and h <= 500 then
		return true
	end

	return false
end

local function close_brave_notification_popup(win)
	if is_preserved_tui(win) or not is_brave_notification_popup(win) then
		return
	end
	hl.timer(function()
		hl.dispatch(hl.dsp.window.close({ window = win }))
	end, { timeout = 1, type = "oneshot" })
end

local function brave_app_to_floating(win)
	if is_preserved_tui(win) then
		return
	end
	if is_brave_notification_popup(win) then
		close_brave_notification_popup(win)
	end
end

local DASHBOARD_WORKSPACE = 10

local function is_pinned_dashboard(win)
	if not win then
		return false
	end
	local class = win.class or win.initial_class or ""
	local title = win.title or win.initial_title or ""
	if class == "com.mitchellh.ghostty" then
		return title == "Evoplayer" or title == "Work" or title == "Dashboard" or title == "Evotop"
	end
	if class == "evo.player" and title == "Evoplayer" then
		return true
	end
	if (class == "evo.dashw" and title == "Work") or (class == "evo.dash" and title == "Dashboard") then
		return true
	end
	if class == "evo.top" then
		return true
	end
	return false
end

-- These panels are summoned from whichever workspace is focused. Move them to
-- workspace 10 without following, and leave them in the tile layout.
local function pin_dashboard(win)
	if not is_pinned_dashboard(win) then
		return
	end
	local ws = win.workspace
	if not ws or ws.id ~= DASHBOARD_WORKSPACE then
		hl.dispatch(hl.dsp.window.move({
			workspace = DASHBOARD_WORKSPACE,
			window = win,
			follow = false,
		}))
	end
	if win.floating then
		hl.dispatch(hl.dsp.window.float({ action = "unset", window = win }))
	end
end

local evogit_popout_addr = nil
local evogit_generation = 0
local evogit_guard = false
local evogit_drag_origin = nil
local evogit_blur_seq = 0
local evogit_blur_pending = false
local POPOUT_BLUR_DISMISS_MS = 1000

local evogit_dismiss_path = (function()
	local runtime = os.getenv("XDG_RUNTIME_DIR")
	if runtime and runtime ~= "" then
		return runtime .. "/evogit-dismissed"
	end
	return "/tmp/evogit-dismissed"
end)()

local function monotonic_ms()
	local file = io.open("/proc/uptime", "r")
	if not file then
		return nil
	end
	local line = file:read("*l")
	file:close()
	local sec = line and tonumber(line:match("^(%d+%.?%d*)"))
	if not sec then
		return nil
	end
	return math.floor(sec * 1000 + 0.5)
end

local TUI_POPOUT_TITLES = {
	GitHub = "github",
	EvoSync = "evosync",
	Watch = "watch",
	Security = "secmon",
	Network = "network",
	["Wi-Fi"] = "wifi",
	Bluetooth = "bluetooth",
	Volume = "audio",
	["Now Playing"] = "nowplaying",
	Battery = "battery",
	BTC = "btc",
	SPCX = "spcx",
	Weather = "weather",
	Calendar = "calendar",
}

local function tui_popout_slug(win)
	if not win then
		return nil
	end
	local title = win.title or ""
	local initial = win.initial_title or win.initialTitle or ""
	return TUI_POPOUT_TITLES[title] or TUI_POPOUT_TITLES[initial]
end

local function is_centered_tui_popout(win)
	if not win then
		return false
	end
	local class = win.class or win.initial_class or win.initialClass or ""
	if class == "evo.run" or class == "evorun" then
		return true
	end
	if class == "com.mitchellh.ghostty" or class == "evo.panel" then
		local title = win.title or ""
		local initial = win.initial_title or win.initialTitle or ""
		return title == "Runner" or initial == "Runner" or title == "Power" or initial == "Power"
	end
	return false
end

local function is_evogit_window(win)
	if not win then
		return false
	end
	if is_centered_tui_popout(win) then
		return true
	end
	local class = win.class or win.initial_class or win.initialClass or ""
	if class == "evo.panel" or class == "com.mitchellh.ghostty" then
		return tui_popout_slug(win) ~= nil
	end
	return false
end

local evopanel_dismiss_path = (function()
	local runtime = os.getenv("XDG_RUNTIME_DIR")
	if runtime and runtime ~= "" then
		return runtime .. "/evopanel-dismissed"
	end
	return "/tmp/evopanel-dismissed"
end)()

local evopanel_pinned_path = (function()
	local runtime = os.getenv("XDG_RUNTIME_DIR")
	if runtime and runtime ~= "" then
		return runtime .. "/evopanel-pinned"
	end
	return "/tmp/evopanel-pinned"
end)()

local function is_evopanel_pinned(win)
	local f = io.open(evopanel_pinned_path, "r")
	if not f then
		return false
	end
	local content = (f:read("*l") or ""):gsub("%s+$", "")
	f:close()
	if content == "" then
		return false
	end
	local slug = tui_popout_slug(win)
	return slug ~= nil and content == slug
end

local function record_evogit_dismiss(win)
	local now_ms = monotonic_ms()
	if not now_ms then
		return
	end
	local slug = tui_popout_slug(win) or "github"
	if slug == "github" then
		local file = io.open(evogit_dismiss_path, "w")
		if file then
			file:write(tostring(now_ms), "\n")
			file:close()
		end
	end
	local panel = io.open(evopanel_dismiss_path, "w")
	if not panel then
		return
	end
	panel:write(slug, " ", tostring(now_ms), "\n")
	panel:close()
end

local function clear_evogit_dismiss()
	os.remove(evogit_dismiss_path)
	os.remove(evopanel_dismiss_path)
	os.remove(evopanel_pinned_path)
end

local function window_addr(win)
	if not win or not win.address then
		return nil
	end
	return tostring(win.address)
end

local function window_pos(win)
	if not win then
		return nil, nil
	end
	local at = win.at or {}
	return at.x or at[1], at.y or at[2]
end

local function is_evogit_drag_moved(win)
	if not evogit_drag_origin or not win then
		return false
	end
	if window_addr(win) ~= evogit_drag_origin.addr then
		return false
	end
	local nx, ny = window_pos(win)
	local nw, nh = window_size(win)
	if not nx or not ny then
		return false
	end
	-- Ignore programmatic height auto-fit resizes (which change h while keeping bottom-anchor/width).
	if evogit_drag_origin.w and evogit_drag_origin.h and (nw ~= evogit_drag_origin.w or nh ~= evogit_drag_origin.h) then
		return false
	end
	return math.abs(nx - evogit_drag_origin.x) > 3
		or math.abs(ny - evogit_drag_origin.y) > 3
end

local function cancel_evogit_blur_dismiss()
	evogit_blur_pending = false
	evogit_blur_seq = evogit_blur_seq + 1
end

local function clear_evogit_popout()
	evogit_popout_addr = nil
	evogit_guard = false
	evogit_drag_origin = nil
	evogit_generation = evogit_generation + 1
	cancel_evogit_blur_dismiss()
end

local function position_evogit_popout(win)
	if not win or not win.floating then
		return
	end
	local mon = win.monitor or hl.get_active_monitor()
	if not mon then
		return
	end
	local scale = (mon.scale and mon.scale > 0) and mon.scale or 1
	local mon_h = math.floor((mon.height or 1080) / scale + 0.5)
	local mon_y = mon.y or 0
	local res = mon.reserved or {}
	local r_top = res.top or res[2] or 0
	local r_bot = res.bottom or res[4] or 0
	local is_top
	if r_top > 0 and r_bot == 0 then
		is_top = true
	elseif r_bot > 0 and r_top == 0 then
		is_top = false
	else
		is_top = shell_bar_is_top()
	end
	local cur_x, cur_y = window_pos(win)
	local _, win_h = window_size(win)
	if not cur_x or not cur_y or not win_h or win_h <= 0 then
		return
	end
	local target_y
	if is_top then
		target_y = mon_y + (r_top > 0 and (r_top + 10) or 44)
	else
		target_y = mon_y + mon_h - win_h - (r_bot > 0 and (r_bot + 10) or 44)
	end
	if math.abs(cur_y - target_y) > 2 then
		hl.dispatch(hl.dsp.window.move({ x = cur_x, y = target_y, relative = false, window = win }))
	end
end

local function track_evogit_open(win)
	if not is_evogit_window(win) then
		return false
	end
	local addr = window_addr(win)
	if not addr or not win.floating then
		return true
	end
	if not is_centered_tui_popout(win) then
		position_evogit_popout(win)
	end
	local prev_addr = evogit_popout_addr
	if prev_addr and prev_addr ~= addr then
		local prev_win = hl.get_window("address:" .. prev_addr)
		if prev_win and prev_win.mapped and prev_win.floating then
			hl.dispatch(hl.dsp.window.close({ window = prev_win }))
		end
	end
	-- Close any other mapped floating popout so panel switches never stack or stick.
	for _, other in ipairs(hl.get_windows() or {}) do
		local oaddr = window_addr(other)
		if other and other.mapped and other.floating and oaddr and oaddr ~= addr and oaddr ~= prev_addr and is_evogit_window(other) then
			hl.dispatch(hl.dsp.window.close({ window = other }))
		end
	end
	clear_evogit_dismiss()
	cancel_evogit_blur_dismiss()
	evogit_popout_addr = addr
	evogit_drag_origin = nil
	evogit_generation = evogit_generation + 1
	evogit_guard = true
	local generation = evogit_generation
	hl.timer(function()
		if generation ~= evogit_generation then
			return
		end
		evogit_guard = false
	end, { timeout = 250, type = "oneshot" })
	return true
end

local function dismiss_evogit_if_blurred(active_win)
	if not evogit_popout_addr then
		return
	end
	local active_addr = window_addr(active_win)
	if active_addr == evogit_popout_addr then
		cancel_evogit_blur_dismiss()
		return
	end
	if evogit_guard then
		return
	end
	local addr = evogit_popout_addr
	local win = hl.get_window("address:" .. addr)
	if not win or not win.mapped or not win.floating then
		clear_evogit_popout()
		return
	end
	if is_evopanel_pinned(win) or is_evogit_drag_moved(win) then
		cancel_evogit_blur_dismiss()
		return
	end
	if evogit_blur_pending then
		return
	end
	evogit_blur_pending = true
	evogit_blur_seq = evogit_blur_seq + 1
	local blur_seq = evogit_blur_seq
	local generation = evogit_generation
	hl.timer(function()
		if blur_seq ~= evogit_blur_seq or generation ~= evogit_generation then
			return
		end
		evogit_blur_pending = false
		if evogit_popout_addr ~= addr or evogit_guard then
			return
		end
		if window_addr(hl.get_active_window()) == addr then
			return
		end
		local cur = hl.get_window("address:" .. addr)
		if not cur or not cur.mapped or not cur.floating then
			clear_evogit_popout()
			return
		end
		if is_evopanel_pinned(cur) or is_evogit_drag_moved(cur) then
			return
		end
		clear_evogit_popout()
		record_evogit_dismiss(cur)
		hl.dispatch(hl.dsp.window.close({ window = cur }))
	end, { timeout = POPOUT_BLUR_DISMISS_MS, type = "oneshot" })
end

local function on_evogit_closed(win)
	if not evogit_popout_addr or not win then
		return
	end
	if window_addr(win) == evogit_popout_addr then
		os.remove(evopanel_pinned_path)
		clear_evogit_popout()
	end
end

for _, win in ipairs(hl.get_windows() or {}) do
	if win and win.mapped and win.floating and is_evogit_window(win) then
		evogit_popout_addr = window_addr(win)
		break
	end
end

hl.on("window.open", function(win)
	if track_evogit_open(win) then
		return
	end
	if window_mode then
		if hl_elena_on_open then
			hl_elena_on_open(win)
		end
		return
	end
	brave_app_to_floating(win)
	pin_dashboard(win)
end)

hl.on("window.active", dismiss_evogit_if_blurred)

hl.on("window.update_state", function(win, changes)
	if not evogit_popout_addr or not win then
		return
	end
	if window_addr(win) ~= evogit_popout_addr then
		return
	end
	if (changes and changes.float == false) or not win.floating then
		clear_evogit_popout()
	end
end)

hl.on("workspace.active", function(ws)
	if not evogit_popout_addr or evogit_guard then
		return
	end
	local win = hl.get_window("address:" .. evogit_popout_addr)
	if not win or not win.mapped or not win.floating then
		clear_evogit_popout()
		return
	end
	if win.pinned or is_evopanel_pinned(win) or is_evogit_drag_moved(win) then
		return
	end
	if ws and win.workspace and win.workspace.id ~= ws.id then
		clear_evogit_popout()
		record_evogit_dismiss(win)
		hl.dispatch(hl.dsp.window.close({ window = win }))
	end
end)

hl.on("window.close", on_evogit_closed)
hl.on("window.destroy", on_evogit_closed)

if not window_mode then
	-- When a floating TUI bar popout is Super-dragged and released, detach it straight into tiling.
	hl.bind("mouse:272", function()
		if not evogit_popout_addr then
			evogit_drag_origin = nil
			return
		end
		local win = hl.get_window("address:" .. evogit_popout_addr)
		if not win or not win.mapped or not win.floating then
			evogit_drag_origin = nil
			return
		end
		local x, y = window_pos(win)
		local w, h = window_size(win)
		if x and y then
			evogit_drag_origin = { addr = evogit_popout_addr, x = x, y = y, w = w, h = h }
		else
			evogit_drag_origin = nil
		end
	end, {
		non_consuming = true,
		ignore_mods = true,
		transparent = true,
	})

	hl.bind("mouse:272", function()
		local origin = evogit_drag_origin
		evogit_drag_origin = nil
		if not origin then
			return
		end
		hl.timer(function()
			if evogit_popout_addr ~= origin.addr then
				return
			end
			local win = hl.get_window("address:" .. origin.addr)
			if not win or not win.mapped or not win.floating then
				return
			end
			local nx, ny = window_pos(win)
			local nw, nh = window_size(win)
			if origin.w and origin.h and (nw ~= origin.w or nh ~= origin.h) then
				return
			end
			if nx and ny and (math.abs(nx - origin.x) > 3 or math.abs(ny - origin.y) > 3) then
				clear_evogit_popout()
				hl.dispatch(hl.dsp.window.float({ action = "unset", window = win }))
			end
		end, { timeout = 20, type = "oneshot" })
	end, {
		release = true,
		non_consuming = true,
		ignore_mods = true,
		transparent = true,
	})

	hl.on("window.open_early", pin_dashboard)
	hl.on("window.title", pin_dashboard)
end
