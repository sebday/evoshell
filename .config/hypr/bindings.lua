-- Hyprland keybindings for evoshell and desktop.

local home = os.getenv("HOME") or ""
local evo = home .. "/.local/bin/evo"
local evodash = home .. "/.local/bin/evodash"
local evoplayer = home .. "/.local/bin/evoplayer"
local evotop = home .. "/.local/bin/evotop"
local shell_ipc = evo .. " ipc"

local browser = "brave"
local terminal = "ghostty"

local window_mode = require("mode").window_mode
local start_toggle = "bash -c 'mkdir -p \"${XDG_RUNTIME_DIR:-/tmp}/evoshell\" && touch \"${XDG_RUNTIME_DIR:-/tmp}/evoshell/start-toggle\"'"

local function bindd(keys, description, dispatcher, flags)
	flags = flags or {}
	flags.description = description
	hl.bind(keys, dispatcher, flags)
end

local function install_super_mouse_binds()
	bindd("SUPER + mouse:272", "Move window with mouse", hl.dsp.window.drag(), { mouse = true })
	bindd("SUPER + mouse:273", "Resize window with mouse", hl.dsp.window.resize(), { mouse = true })
end

-- Mouse back/forward side buttons: always passed through (Brave etc. keep native nav), and
-- EvoFiles additionally gets Alt+Left/Right since Blood's Wayland backend only reports the left button.
local function is_evofiles(win)
	if not win then
		return false
	end
	local cls = (win.class or win.initial_class or ""):lower()
	return cls == "evofiles" or (win.title or ""):sub(1, 8) == "EvoFiles"
end
for button, key in pairs({ ["mouse:275"] = "Left", ["mouse:276"] = "Right" }) do
	bindd(button, "EvoFiles directory " .. (key == "Left" and "back" or "forward"), function()
		local win = hl.get_active_window()
		if is_evofiles(win) then
			hl.dispatch(hl.dsp.send_shortcut({ mods = "ALT", key = key, window = win }))
		end
	end, { non_consuming = true })
end

-- Hardware, media, and screenshot keys shared by both window and tiling modes.
bindd("XF86AudioRaiseVolume", "Volume up", hl.dsp.exec_cmd(shell_ipc .. " evo.sys.media.audio stepUp"), { locked = true, repeating = true })
bindd("XF86AudioLowerVolume", "Volume down", hl.dsp.exec_cmd(shell_ipc .. " evo.sys.media.audio stepDown"), { locked = true, repeating = true })
bindd("XF86AudioMute", "Mute volume", hl.dsp.exec_cmd(shell_ipc .. " evo.sys.media.audio toggleMute"), { locked = true, repeating = true })
bindd("XF86AudioPlay", "Play/Pause media", hl.dsp.exec_cmd(evo .. " media play-pause"), { locked = true })
bindd("XF86AudioPause", "Pause media", hl.dsp.exec_cmd(evo .. " media play-pause"), { locked = true })
bindd("XF86AudioNext", "Next media track", hl.dsp.exec_cmd(evo .. " media next"), { locked = true })
bindd("XF86AudioPrev", "Previous media track", hl.dsp.exec_cmd(evo .. " media prev"), { locked = true })
bindd("XF86MonBrightnessUp", "Brightness up", hl.dsp.exec_cmd("brightnessctl set +5%"), { locked = true, repeating = true })
bindd("XF86MonBrightnessDown", "Brightness down", hl.dsp.exec_cmd("brightnessctl set 5%-"), { locked = true, repeating = true })
bindd("XF86PowerOff", "Power menu", hl.dsp.exec_cmd(shell_ipc .. " shell toggle power"), { locked = true })
bindd("PRINT", "Screenshot", hl.dsp.exec_cmd("evosnap"))
-- Lid close locks even when logind ignores the switch, such as while docked.
-- Suspend still belongs to logind; the lock service locks again before sleep.
bindd("switch:on:Lid Switch", "Lock on lid close", hl.dsp.exec_cmd(evo .. " system lock"), { locked = true })

if window_mode then
	local function snap_active(side)
		if hl_elena_snap then
			hl_elena_snap(hl.get_active_window(), side)
		end
	end

	local function minimize_active()
		local win = hl.get_active_window()
		if not win then
			return
		end
		hl.dispatch(hl.dsp.window.move({ workspace = "special:minimized", window = win, follow = false }))
	end

	local function show_desktop_toggle()
		local ws = hl.get_active_workspace()
		if not ws then
			return
		end
		local wins = hl.get_workspace_windows(ws.id) or {}
		if #wins > 0 then
			for _, w in ipairs(wins) do
				if w then
					hl.dispatch(hl.dsp.window.move({ workspace = "special:minimized", window = w, follow = false }))
				end
			end
			return
		end
		local all = hl.get_windows() or {}
		for _, w in ipairs(all) do
			if w and w.workspace and w.workspace.name == "special:minimized" then
				hl.dispatch(hl.dsp.window.move({ workspace = ws.id, window = w, follow = false }))
			end
		end
	end

	bindd("SUPER + Super_L", "Start Menu", hl.dsp.exec_cmd(start_toggle), { release = true })
	bindd("SUPER + D", "Start Menu", hl.dsp.exec_cmd(start_toggle))
	bindd("SUPER + R", "Runner", hl.dsp.exec_cmd(shell_ipc .. " shell toggle runner"))
	bindd("SUPER + Escape", "Power", hl.dsp.exec_cmd(shell_ipc .. " shell toggle power"))
	bindd("SUPER + L", "Lock Screen", hl.dsp.exec_cmd(evo .. " system lock"))
	bindd("SUPER + F5", "Restart evoshell", hl.dsp.exec_cmd(evo .. " system restart"))
	bindd("SUPER + Home", "Theme picker", hl.dsp.exec_cmd(shell_ipc .. " shell toggle themes"))
	bindd("SUPER + V", "Clipboard", hl.dsp.exec_cmd(shell_ipc .. " shell toggle clipboard"))

	bindd("SUPER + SHIFT + S", "Screenshot", hl.dsp.exec_cmd("evosnap"))

	bindd("SUPER + E", "Files (EvoFiles)", hl.dsp.exec_cmd(home .. "/.local/bin/evofiles"))
	bindd("SUPER + Return", "Terminal", hl.dsp.exec_cmd(terminal))
	bindd("SUPER + 1", "Brave Browser", hl.dsp.exec_cmd(browser))

	bindd("ALT + F4", "Close Active Window", hl.dsp.window.close())
	bindd("SUPER + W", "Close Active Window", hl.dsp.window.close())
	bindd("SUPER + M", "Minimize Window", minimize_active)
	bindd("SUPER + SHIFT + D", "Show Desktop", show_desktop_toggle)
	bindd("SUPER + F", "Fullscreen", hl.dsp.window.fullscreen({ mode = "fullscreen", action = "toggle" }))
	bindd("SUPER + Up", "Maximize Window", function()
		if hl_elena_toggle_max then
			hl_elena_toggle_max()
		end
	end)
	bindd("SUPER + Down", "Restore or Minimize Window", function()
		if hl_elena_down then
			hl_elena_down()
		else
			minimize_active()
		end
	end)
	bindd("SUPER + Left", "Snap Window Left", function() snap_active("left") end)
	bindd("SUPER + Right", "Snap Window Right", function() snap_active("right") end)

	bindd("ALT + Tab", "Next Window", function()
		if hl_elena_cycle_windows then
			hl_elena_cycle_windows(false)
		end
	end)
	bindd("ALT + SHIFT + Tab", "Previous Window", function()
		if hl_elena_cycle_windows then
			hl_elena_cycle_windows(true)
		end
	end)
	bindd("SUPER + Tab", "Next Window", function()
		if hl_elena_cycle_windows then
			hl_elena_cycle_windows(false)
		end
	end)
	bindd("SUPER + SHIFT + Tab", "Previous Window", function()
		if hl_elena_cycle_windows then
			hl_elena_cycle_windows(true)
		end
	end)

	install_super_mouse_binds()
	return
end

-- Evoshell panels and system
bindd("SUPER + Escape", "Power", hl.dsp.exec_cmd(shell_ipc .. " shell toggle power"))
bindd("SUPER + minus", "Previous wallpaper", hl.dsp.exec_cmd(shell_ipc .. " shell wallpaper prev"))
bindd("SUPER + equal", "Next wallpaper", hl.dsp.exec_cmd(shell_ipc .. " shell wallpaper next"))
bindd("SUPER + ALT + minus", "Previous theme", hl.dsp.exec_cmd(shell_ipc .. " shell theme prev"))
bindd("SUPER + ALT + equal", "Next theme", hl.dsp.exec_cmd(shell_ipc .. " shell theme next"))
bindd("SUPER + Home", "Theme picker", hl.dsp.exec_cmd(shell_ipc .. " shell toggle themes"))
bindd("SUPER + L", "Lock Screen", hl.dsp.exec_cmd(evo .. " system lock"))
bindd("SUPER + F5", "Restart evoshell", hl.dsp.exec_cmd(evo .. " system restart"))
bindd("SUPER + I", "Colour Picker", hl.dsp.exec_cmd("hyprpicker -al"))
bindd("SUPER + D", "Start Menu", hl.dsp.exec_cmd(start_toggle))
bindd("SUPER + R", "Runner", hl.dsp.exec_cmd(shell_ipc .. " shell toggle runner"))
bindd("SUPER + V", "Clipboard", hl.dsp.exec_cmd(shell_ipc .. " shell toggle clipboard"))
bindd("SUPER + ALT + D", "Home Dashboard", hl.dsp.exec_cmd(evodash .. " --home --launch toggle"))
bindd("SUPER + ALT + W", "Work Dashboard", hl.dsp.exec_cmd(evodash .. " --work --launch toggle"))
bindd("SUPER + ALT + P", "Evoplayer", hl.dsp.exec_cmd(evoplayer .. " --launch toggle"))
bindd("SUPER + ALT + T", "Evotop", hl.dsp.exec_cmd(evotop .. " --launch toggle"))

bindd("SUPER + PRINT", "Record screen, window, or region", hl.dsp.exec_cmd(evo .. " record"))

-- Desktop: programs and window management
bindd("SUPER + Return", "Terminal", hl.dsp.exec_cmd(terminal))
-- Tiled Ghostty running the Antigravity CLI. No TUI.float class, so it joins the layout.
bindd(
	"SUPER + ALT + Return",
	"Antigravity",
	hl.dsp.exec_cmd(terminal .. " --gtk-single-instance=false -e " .. home .. "/.local/bin/agy")
)
bindd("SUPER + grave", "Toggle quake console", function()
	require("qconsole").toggle()
end)
bindd("SUPER + space", "File Manager (EvoFiles)", hl.dsp.exec_cmd(home .. "/.local/bin/evofiles"))
bindd("SUPER + W", "Close Active Window", hl.dsp.window.close())
bindd("SUPER + T", "Toggle Floating Window", hl.dsp.window.float({ action = "toggle" }))
bindd("SUPER + F", "Fullscreen", hl.dsp.window.fullscreen({ mode = "fullscreen", action = "toggle" }))
bindd("SUPER + J", "Toggle Split Direction", hl.dsp.layout("togglesplit"))
bindd("SUPER + BackSpace", "Toggle window transparency", function()
	local window = hl.get_active_window()
	if window then
		hl.dispatch(hl.dsp.window.set_prop({ prop = "opaque", value = "toggle", window = window }))
	end
end)

bindd("SUPER + 1", "Brave Browser", hl.dsp.exec_cmd(browser))
bindd("SUPER + 2", "Brave Incognito", hl.dsp.exec_cmd(browser .. " --incognito"))
bindd("SUPER + 3", "Brave Tor", hl.dsp.exec_cmd(browser .. " --tor"))

bindd("SUPER + KP_End", "Workspace 1", hl.dsp.focus({ workspace = 1 }))
bindd("SUPER + KP_Down", "Workspace 2", hl.dsp.focus({ workspace = 2 }))
bindd("SUPER + KP_Next", "Workspace 3", hl.dsp.focus({ workspace = 3 }))
bindd("SUPER + KP_Left", "Workspace 4", hl.dsp.focus({ workspace = 4 }))
bindd("SUPER + KP_Begin", "Workspace 5", hl.dsp.focus({ workspace = 5 }))
bindd("SUPER + KP_Right", "Workspace 6", hl.dsp.focus({ workspace = 6 }))
bindd("SUPER + KP_Home", "Workspace 7", hl.dsp.focus({ workspace = 7 }))
bindd("SUPER + KP_Up", "Workspace 8", hl.dsp.focus({ workspace = 8 }))
bindd("SUPER + KP_Prior", "Workspace 9", hl.dsp.focus({ workspace = 9 }))
bindd("SUPER + KP_Insert", "Workspace 10", hl.dsp.focus({ workspace = 10 }))
bindd("SUPER + KP_Add", "Toggle Scratchpad", hl.dsp.workspace.toggle_special("magic"))
bindd("SUPER + SHIFT + KP_Add", "Move Window to Scratchpad", hl.dsp.window.move({ workspace = "special:magic" }))

bindd("SUPER + left", "Move Focus Left", hl.dsp.focus({ direction = "left" }))
bindd("SUPER + right", "Move Focus Right", hl.dsp.focus({ direction = "right" }))
bindd("SUPER + up", "Move Focus Up", hl.dsp.focus({ direction = "up" }))
bindd("SUPER + down", "Move Focus Down", hl.dsp.focus({ direction = "down" }))

bindd("SUPER + Tab", "Cycle to Next Workspace", hl.dsp.focus({ workspace = "e+1" }))
bindd("SUPER + mouse_down", "Cycle to Next Workspace", hl.dsp.focus({ workspace = "e+1" }))
bindd("SUPER + mouse_up", "Cycle to Previous Workspace", hl.dsp.focus({ workspace = "e-1" }))

for i = 1, 10 do
	local keys = {
		[1] = "KP_End",
		[2] = "KP_Down",
		[3] = "KP_Next",
		[4] = "KP_Left",
		[5] = "KP_Begin",
		[6] = "KP_Right",
		[7] = "KP_Home",
		[8] = "KP_Up",
		[9] = "KP_Prior",
		[10] = "KP_Insert",
	}
	bindd(
		"SUPER + SHIFT + " .. keys[i],
		"Move Active Window to Workspace " .. i,
		hl.dsp.window.move({ workspace = i, follow = false })
	)
end

install_super_mouse_binds()
bindd("SUPER + SHIFT + left", "Move Window Left", hl.dsp.window.move({ direction = "left" }))
bindd("SUPER + SHIFT + right", "Move Window Right", hl.dsp.window.move({ direction = "right" }))
bindd("SUPER + SHIFT + up", "Move Window Up", hl.dsp.window.move({ direction = "up" }))
bindd("SUPER + SHIFT + down", "Move Window Down", hl.dsp.window.move({ direction = "down" }))

bindd(
	"SUPER + CTRL + right",
	"Resize window wider",
	hl.dsp.window.resize({ x = 50, y = 0, relative = true }),
	{ repeating = true }
)
bindd(
	"SUPER + CTRL + left",
	"Resize window narrower",
	hl.dsp.window.resize({ x = -50, y = 0, relative = true }),
	{ repeating = true }
)
bindd(
	"SUPER + CTRL + up",
	"Resize window shorter",
	hl.dsp.window.resize({ x = 0, y = -50, relative = true }),
	{ repeating = true }
)
bindd(
	"SUPER + CTRL + down",
	"Resize window taller",
	hl.dsp.window.resize({ x = 0, y = 50, relative = true }),
	{ repeating = true }
)
