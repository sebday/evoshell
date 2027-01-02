-- Clean event-driven Windows-mode window helpers for Hyprland.
-- Zero polling timers, zero passive mouse taps, zero patched hyprbars files.
-- New managed windows open maximized; titlebar double-click or Super+Up toggles
-- between maximized and restored floating; Super+Left/Right snaps to 50% halves;
-- dragging by the titlebar moves windows freely like standard Windows.

local window_mode = require("mode").window_mode

local saved_rect = {}

local POPOUT_TITLES = {
	GitHub = true, EvoSync = true, Watch = true, Security = true, Network = true,
	["Wi-Fi"] = true, Bluetooth = true,
	Audio = true, Volume = true, Battery = true, BTC = true, SPCX = true,
	["Now Playing"] = true, Weather = true, Calendar = true,
	Power = true, Authenticate = true,
}

local function window_key(win)
	if not win or not win.address then
		return nil
	end
	return tostring(win.address)
end

local function geom_of(win)
	if not win then
		return nil
	end
	local at = win.at or {}
	local size = win.size or {}
	local x = at.x or at[1]
	local y = at.y or at[2]
	local w = size.x or size.w or size[1] or win.width
	local h = size.y or size.h or size[2] or win.height
	if not x or not y or not w or not h then
		return nil
	end
	return { x = x, y = y, w = w, h = h }
end

local function border_size_for(win)
	if is_evoshell_popout(win) then
		return 0
	end
	local ok, val = pcall(function()
		return hl.get_config("general.border_size")
	end)
	if ok and type(val) == "number" and val >= 0 then
		return math.floor(val)
	end
	return 2
end

local function work_area_for(win)
	local mon = (win and win.monitor) or hl.get_active_monitor()
	if not mon then
		return nil
	end
	local res = mon.reserved or {}
	local left = res.left or 0
	local top = res.top or 0
	local right = res.right or 0
	local bottom = res.bottom or 0
	local scale = (mon.scale and mon.scale > 0) and mon.scale or 1
	local raw_w = mon.width or 1920
	local raw_h = mon.height or 1080
	if mon.transform and (mon.transform % 2 == 1) then
		raw_w, raw_h = raw_h, raw_w
	end
	local logical_w = math.floor(raw_w / scale + 0.5)
	local logical_h = math.floor(raw_h / scale + 0.5)
	local mx = (mon.x or 0) + left
	local my = (mon.y or 0) + top
	local mw = logical_w - left - right
	local mh = logical_h - top - bottom
	return { x = mx, y = my, w = math.max(300, mw), h = math.max(200, mh) }
end

local function is_evoshell_popout(win)
	if not win then
		return false
	end
	local cls = win.class or win.initial_class or win.initialClass or ""
	if cls == "evo.git" or cls == "evogit" or cls == "evo.panel" or cls == "evobar" then
		return true
	end
	if cls == "com.mitchellh.ghostty" then
		local t = win.title or ""
		local it = win.initial_title or win.initialTitle or ""
		if POPOUT_TITLES[t] or POPOUT_TITLES[it] then
			return true
		end
	end
	return false
end

local function hyprbar_height(win)
	if is_evoshell_popout(win) then
		return 0
	end
	if hl.plugin and hl.plugin.hyprbars then
		return 28
	end
	return 0
end

local function max_geom(area, bar_h, b)
	b = b or 0
	return {
		x = area.x + b,
		y = area.y + bar_h + b,
		w = math.max(200, area.w - 2 * b),
		h = math.max(200, area.h - bar_h - 2 * b),
	}
end

local function half_geom(area, bar_h, side, b)
	b = b or 0
	local left_w = math.floor(area.w / 2)
	local right_w = area.w - left_w
	local h = math.max(200, area.h - bar_h - 2 * b)
	if side == "right" then
		return {
			x = area.x + left_w + b,
			y = area.y + bar_h + b,
			w = math.max(200, right_w - 2 * b),
			h = h,
		}
	end
	return {
		x = area.x + b,
		y = area.y + bar_h + b,
		w = math.max(200, left_w - 2 * b),
		h = h,
	}
end

local function centered_restore_geom(area, bar_h, b)
	b = b or 0
	local w = math.max(640, math.floor(area.w * 0.74))
	local h = math.max(420, math.floor((area.h - bar_h) * 0.80))
	local x = area.x + math.floor((area.w - w) / 2)
	local y = area.y + bar_h + b + math.floor((area.h - bar_h - 2 * b - h) / 2)
	return { x = x, y = y, w = w, h = h }
end

local function near_rect(win, rect, tol)
	local g = geom_of(win)
	if not g or not rect then
		return false
	end
	tol = tol or 24
	return math.abs(g.x - rect.x) <= tol
		and math.abs(g.y - rect.y) <= tol
		and math.abs(g.w - rect.w) <= tol
		and math.abs(g.h - rect.h) <= tol
end

local function has_floating_tag(win)
	local tags = win and win.tags
	if type(tags) == "string" then
		return tags:find("floating-window", 1, true) ~= nil
	end
	if type(tags) == "table" then
		for _, tag in pairs(tags) do
			if tag == "floating-window" then
				return true
			end
		end
	end
	return false
end

local function is_small_popup(win)
	local g = geom_of(win)
	if not g then
		return false
	end
	return g.w > 0 and g.h > 0 and g.w <= 700 and g.h <= 500
end

function hl_elena_is_managed(win)
	if not win or not win.mapped then
		return false
	end
	if win.workspace and win.workspace.name == "special:minimized" then
		return false
	end
	local class = win.class or ""
	if class == "" or is_evoshell_popout(win) or class == "xdg-desktop-portal-gtk" then
		return false
	end
	if class:match("^TUI%.float") or class:match("floating%-window") or has_floating_tag(win) then
		return false
	end
	if is_small_popup(win) then
		return false
	end
	return true
end

local function apply_rect(win, rect)
	if not win or not rect then
		return
	end
	if not win.floating then
		hl.dispatch(hl.dsp.window.float({ action = "set", window = win }))
	end
	hl.dispatch(hl.dsp.window.resize({
		x = rect.w,
		y = rect.h,
		relative = false,
		window = win,
	}))
	hl.dispatch(hl.dsp.window.move({
		x = rect.x,
		y = rect.y,
		relative = false,
		window = win,
	}))
	hl.dispatch(hl.dsp.window.alter_zorder({ mode = "top", window = win }))
end

function hl_elena_clear_max(win)
	local key = window_key(win)
	if key then
		saved_rect[key] = nil
	end
end

function hl_elena_raise_window(win)
	if not win or not win.address or is_evoshell_popout(win) then
		return
	end
	hl.dispatch(hl.dsp.focus({ window = win }))
	hl.dispatch(hl.dsp.window.alter_zorder({ mode = "top", window = win }))
	hl.dispatch(hl.dsp.window.bring_to_top())
end

local function is_fullscreen_win(win)
	return win and win.fullscreen and win.fullscreen ~= 0
end

local function unset_fullscreen_if_needed(win)
	if is_fullscreen_win(win) then
		hl.dispatch(hl.dsp.window.fullscreen({ mode = "fullscreen", action = "unset", window = win }))
	end
end

local function is_maximized_win(win, area, bar_h, b)
	return near_rect(win, max_geom(area, bar_h, b), 24)
end

local function is_snapped_win(win, area, bar_h, b)
	return near_rect(win, half_geom(area, bar_h, "left", b), 24)
		or near_rect(win, half_geom(area, bar_h, "right", b), 24)
end

local function save_restore_rect(win, area, bar_h, b)
	local key = window_key(win)
	if not key or is_fullscreen_win(win) or is_maximized_win(win, area, bar_h, b) or is_snapped_win(win, area, bar_h, b) then
		return
	end
	local cur = geom_of(win)
	if cur then
		saved_rect[key] = cur
	end
end

function hl_elena_snap(win, side)
	win = win or hl.get_active_window()
	if not win or not win.address then
		return
	end
	local area = work_area_for(win)
	if not area then
		return
	end
	local bar_h = hyprbar_height(win)
	local b = border_size_for(win)
	save_restore_rect(win, area, bar_h, b)
	unset_fullscreen_if_needed(win)
	local rect = half_geom(area, bar_h, side == "right" and "right" or "left", b)
	apply_rect(win, rect)
	hl_elena_raise_window(win)
end

function hl_elena_set_max(win)
	win = win or hl.get_active_window()
	if not win or not win.address then
		return
	end
	local area = work_area_for(win)
	if not area then
		return
	end
	local bar_h = hyprbar_height(win)
	local b = border_size_for(win)
	save_restore_rect(win, area, bar_h, b)
	unset_fullscreen_if_needed(win)
	local mrect = max_geom(area, bar_h, b)
	apply_rect(win, mrect)
	hl_elena_raise_window(win)
end

function hl_elena_toggle_max(win)
	win = win or hl.get_active_window()
	if not win or not win.address then
		return
	end
	local area = work_area_for(win)
	if not area then
		return
	end
	local bar_h = hyprbar_height(win)
	local b = border_size_for(win)
	if is_fullscreen_win(win) then
		hl_elena_set_max(win)
		return
	end
	if is_maximized_win(win, area, bar_h, b) then
		local key = window_key(win)
		local target = (key and saved_rect[key]) or centered_restore_geom(area, bar_h, b)
		apply_rect(win, target)
		hl_elena_raise_window(win)
		return
	end
	hl_elena_set_max(win)
end

function hl_elena_down(win)
	win = win or hl.get_active_window()
	if not win or not win.address then
		return
	end
	if is_fullscreen_win(win) then
		unset_fullscreen_if_needed(win)
		return
	end
	local area = work_area_for(win)
	if area then
		local bar_h = hyprbar_height(win)
		local b = border_size_for(win)
		if is_maximized_win(win, area, bar_h, b) or is_snapped_win(win, area, bar_h, b) then
			local key = window_key(win)
			local target = (key and saved_rect[key]) or centered_restore_geom(area, bar_h, b)
			apply_rect(win, target)
			hl_elena_raise_window(win)
			return
		end
	end
	hl.dispatch(hl.dsp.window.move({ workspace = "special:minimized", window = win, follow = false }))
end

function hl_elena_on_open(win)
	if not window_mode or not win then
		return
	end
	local addr = win.address and ("address:" .. tostring(win.address)) or nil
	if not addr then
		return
	end
	hl.timer(function()
		local cur = hl.get_window(addr)
		if cur and hl_elena_is_managed(cur) then
			hl_elena_set_max(cur)
		elseif cur then
			hl_elena_raise_window(cur)
		end
	end, { timeout = 40, type = "oneshot" })
end

function hl_elena_focus_window(addr)
	if not addr or addr == "" then
		return
	end
	local win = hl.get_window(addr)
	if not win then
		return
	end
	if win.workspace and win.workspace.name == "special:minimized" then
		local ws = hl.get_active_workspace()
		local ws_id = (ws and ws.id and ws.id > 0) and tostring(ws.id) or "1"
		hl.dispatch(hl.dsp.window.move({ workspace = ws_id, window = win, follow = true }))
	end
	hl_elena_raise_window(win)
end

function hl_elena_minimize_window(addr)
	if not addr or addr == "" then
		return
	end
	local win = hl.get_window(addr)
	if not win then
		return
	end
	hl.dispatch(hl.dsp.window.move({ workspace = "special:minimized", window = win, follow = false }))
end

function hl_elena_cycle_windows(prev)
	local ws = hl.get_active_workspace()
	local ws_id = (ws and ws.id and ws.id > 0) and ws.id or 1
	local wins = {}
	for _, win in ipairs(hl.get_windows() or {}) do
		if win and win.mapped and not is_evoshell_popout(win) then
			local ws_name = win.workspace and win.workspace.name or ""
			local win_ws = win.workspace and win.workspace.id
			if ws_name == "special:minimized" or win_ws == ws_id then
				wins[#wins + 1] = win
			end
		end
	end
	if #wins == 0 then
		return
	end
	table.sort(wins, function(a, b)
		local a_min = (a.workspace and a.workspace.name == "special:minimized") and 1 or 0
		local b_min = (b.workspace and b.workspace.name == "special:minimized") and 1 or 0
		if a_min ~= b_min then
			return a_min < b_min
		end
		local ag = geom_of(a) or { x = 0, y = 0 }
		local bg = geom_of(b) or { x = 0, y = 0 }
		if ag.x ~= bg.x then
			return ag.x < bg.x
		end
		if ag.y ~= bg.y then
			return ag.y < bg.y
		end
		return tostring(a.address or "") < tostring(b.address or "")
	end)
	local active = hl.get_active_window()
	local idx = 1
	if active and active.address then
		for i, win in ipairs(wins) do
			if win.address == active.address then
				idx = i
				break
			end
		end
	end
	local next_idx = prev and (idx - 1) or (idx + 1)
	if next_idx < 1 then
		next_idx = #wins
	elseif next_idx > #wins then
		next_idx = 1
	end
	local target = wins[next_idx]
	if target and target.address then
		hl_elena_focus_window("address:" .. tostring(target.address))
	end
end

function hl_elena_taskbar_click(addr)
	if not addr or addr == "" then
		return
	end
	local win = hl.get_window(addr)
	if not win then
		return
	end
	if win.workspace and win.workspace.name == "special:minimized" then
		hl_elena_focus_window(addr)
		return
	end
	local active = hl.get_active_window()
	if active and active.address == win.address then
		hl_elena_minimize_window(addr)
		return
	end
	hl_elena_focus_window(addr)
end

hl.on("window.destroy", function(win)
	hl_elena_clear_max(win)
end)
