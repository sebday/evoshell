--- @since 26.9.1

local M = {}

local PER_PAGE = 9
local SCAN_LIMIT = 250

local IMAGE_EXTS = {
	jpg = true,
	jpeg = true,
	png = true,
	webp = true,
	gif = true,
	bmp = true,
	avif = true,
	tif = true,
	tiff = true,
	jxl = true,
	heic = true,
}

local FALLBACK_EXT_ICONS = {
	mp4 = { "", "magenta" },
	mkv = { "", "magenta" },
	webm = { "", "magenta" },
	mov = { "", "magenta" },
	avi = { "", "magenta" },
	mp3 = { "", "cyan" },
	flac = { "", "cyan" },
	wav = { "", "cyan" },
	ogg = { "", "cyan" },
	m4a = { "", "cyan" },
	pdf = { "", "red" },
	md = { "", "cyan" },
	html = { "", "yellow" },
	htm = { "", "yellow" },
	css = { "", "blue" },
	js = { "", "yellow" },
	ts = { "", "blue" },
	json = { "", "yellow" },
	toml = { "", "yellow" },
	lua = { "", "blue" },
	py = { "", "yellow" },
	rs = { "", "yellow" },
	blood = { "󰢚", "lightblue" },
	sh = { "", "green" },
	zip = { "", "red" },
	tar = { "", "red" },
	gz = { "", "red" },
	zst = { "", "red" },
	txt = { "", "reset" },
}

local function ext_of(name)
	local dot = name:match(".*%.([^%.]+)$")
	return dot and dot:lower() or nil
end

local function is_image_name(name)
	local ext = ext_of(name)
	return ext ~= nil and IMAGE_EXTS[ext] == true
end

local function nat_key(s)
	return s:lower():gsub("%d+", function(n)
		return string.format("%012d", tonumber(n) or 0)
	end)
end

local function nat_less(a, b)
	local ka, kb = nat_key(a.name), nat_key(b.name)
	if ka == kb then
		return a.name < b.name
	end
	return ka < kb
end

local function cache_dir()
	local base = os.getenv("XDG_CACHE_HOME")
	if not base or base == "" then
		local home = os.getenv("HOME") or "/tmp"
		base = home .. "/.cache"
	end
	return base .. "/yazi/folder-images"
end

local function format_entry_line(item, max_w)
	local icon_text, icon_style, name_style
	local file = item.file

	if file and th and th.icon then
		local ok, icon = pcall(function()
			return th.icon:match(file)
		end)
		if ok and icon and not (file.cha and file.cha.is_dummy and icon.text == "") then
			icon_text = icon.text
			icon_style = icon.style
		end
	end

	if file then
		local ok, st = pcall(function()
			return file:style()
		end)
		if ok and st then
			name_style = st
		end
	end

	if not icon_text then
		if item.is_dir then
			icon_text = ""
			icon_style = ui.Style():fg("blue")
		else
			local ext = ext_of(item.name)
			local fb = ext and FALLBACK_EXT_ICONS[ext]
			if fb then
				icon_text = fb[1]
				icon_style = ui.Style():fg(fb[2])
			else
				icon_text = ""
				icon_style = ui.Style()
			end
		end
	end

	if not name_style then
		name_style = item.is_dir and ui.Style():fg("blue") or ui.Style()
	end

	local label = item.name
	if item.link_to and item.link_to ~= "" then
		label = label .. " -> " .. item.link_to
	end

	local line = ui.Line {
		ui.Span(icon_text .. " "):style(icon_style or ui.Style()),
		ui.Span(label):style(name_style),
	}
	if max_w and max_w > 0 then
		pcall(function()
			line:truncate { max = max_w }
		end)
	end
	return line
end

local function scan_folder(url)
	local entries, err = fs.read_dir(url, { limit = SCAN_LIMIT })
	if not entries then
		return nil, err
	end

	local show_hidden = rt and rt.mgr and rt.mgr.show_hidden or false
	local images, dirs, others = {}, {}, {}

	for _, entry in ipairs(entries) do
		local name = entry.name
		if name and (show_hidden or name:sub(1, 1) ~= ".") then
			local cha = entry.cha
			local is_dir = cha and cha.is_dir or false
			local link_to = entry.link_to and tostring(entry.link_to) or nil
			if is_dir then
				dirs[#dirs + 1] = {
					name = name,
					path = tostring(entry.url),
					is_dir = true,
					link_to = link_to,
					file = entry,
				}
			elseif is_image_name(name) then
				images[#images + 1] = {
					name = name,
					path = tostring(entry.url),
					mtime = cha and cha.mtime or 0,
					file = entry,
				}
			else
				others[#others + 1] = {
					name = name,
					path = tostring(entry.url),
					is_dir = false,
					link_to = link_to,
					file = entry,
				}
			end
		end
	end

	table.sort(dirs, nat_less)
	table.sort(images, nat_less)
	table.sort(others, nat_less)

	return {
		images = images,
		dirs = dirs,
		others = others,
		truncated = #entries >= SCAN_LIMIT,
	}
end

local function grid_shape(count, area)
	-- Terminal cells are roughly 2x taller than wide, so pixel aspect is ~area.w / (area.h * 2)
	local wide = (not area) or (area.w >= area.h * 2.1)
	if count <= 1 then
		return 1, 1, 0, 0
	elseif count == 2 then
		if wide then
			return 2, 1, 440, 330
		else
			return 1, 2, 440, 330
		end
	elseif count <= 4 then
		return 2, 2, 360, 270
	elseif count <= 6 then
		if wide then
			return 3, 2, 300, 225
		else
			return 2, 3, 300, 225
		end
	else
		return 3, 3, 280, 210
	end
end

local function build_grid_image(dir_url, page_imgs, cols, rows, cell_w, cell_h)
	local cdir = cache_dir()
	fs.create("dir_all", Url(cdir))

	local sig_parts = { tostring(dir_url), tostring(cols), tostring(rows), tostring(cell_w), tostring(cell_h) }
	for _, img in ipairs(page_imgs) do
		sig_parts[#sig_parts + 1] = img.name .. "@" .. tostring(img.mtime or 0)
	end
	local key = ya.hash(table.concat(sig_parts, "\0"))
	local target = cdir .. "/" .. key .. ".png"
	local target_url = Url(target)

	if fs.cha(target_url) then
		return target_url
	end

	local tmp = cdir .. "/.tmp_" .. key .. "_" .. ya.hash(tostring(ya.time())) .. ".png"
	local tmp_url = Url(tmp)
	local gap = 10

	local args = { "-y", "-v", "error", "-threads", "4" }
	for _, img in ipairs(page_imgs) do
		args[#args + 1] = "-i"
		args[#args + 1] = img.path
	end

	local filters = {}
	local layout = {}
	local inputs = {}
	for i = 1, #page_imgs do
		local idx = i - 1
		local r = math.floor(idx / cols)
		local c = idx % cols
		filters[#filters + 1] = string.format(
			"[%d:v]scale=%d:%d:force_original_aspect_ratio=decrease:flags=fast_bilinear,format=rgba,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=0x00000000,setsar=1[v%d]",
			idx,
			cell_w,
			cell_h,
			cell_w,
			cell_h,
			idx
		)
		layout[#layout + 1] = string.format("%d_%d", c * (cell_w + gap), r * (cell_h + gap))
		inputs[#inputs + 1] = string.format("[v%d]", idx)
	end

	local fgraph = table.concat(filters, ";")
		.. ";"
		.. table.concat(inputs, "")
		.. string.format("xstack=inputs=%d:layout=%s:fill=0x00000000[out]", #page_imgs, table.concat(layout, "|"))

	args[#args + 1] = "-filter_complex"
	args[#args + 1] = fgraph
	args[#args + 1] = "-map"
	args[#args + 1] = "[out]"
	args[#args + 1] = "-frames:v"
	args[#args + 1] = "1"
	args[#args + 1] = "-compression_level"
	args[#args + 1] = "1"
	args[#args + 1] = tmp

	local output, err = Command("ffmpeg"):arg(args):output()
	if not output or not output.status.success or not fs.cha(tmp_url) then
		fs.remove("file", tmp_url)
		return nil, err or "ffmpeg failed"
	end

	if not fs.rename(tmp_url, target_url) then
		fs.remove("file", tmp_url)
		if fs.cha(target_url) then
			return target_url
		end
		return nil, "rename failed"
	end

	return target_url
end

local function render_folder_list(job, scan)
	local items = {}
	for _, d in ipairs(scan.dirs) do
		items[#items + 1] = d
	end
	for _, f in ipairs(scan.others) do
		items[#items + 1] = f
	end

	if #items == 0 then
		return ya.preview_widget(job, ui.Text("No items"):area(job.area):align(ui.Align.CENTER))
	end

	local skip = job.skip or 0
	local bound = math.max(0, #items - job.area.h)
	if skip > bound then
		return ya.emit("peek", { bound, only_if = job.file.url, upper_bound = true })
	end

	local lines = {}
	for i = skip + 1, math.min(#items, skip + job.area.h) do
		lines[#lines + 1] = format_entry_line(items[i], job.area.w)
	end
	ya.preview_widget(job, ui.List(lines):area(job.area))
end

local function image_header_text(scan, page, pages, first_idx, last_idx)
	local total = #scan.images
	if pages > 1 then
		return string.format("%d images (%d-%d · page %d/%d · J/K)", total, first_idx, last_idx, page, pages)
	elseif total == 1 then
		return string.format("1 image · %s", scan.images[1].name)
	else
		return string.format("%d images", total)
	end
end

function M:peek(job)
	local start = os.clock()
	local scan, err = scan_folder(job.file.url)
	if not scan then
		return ya.preview_widget(
			job,
			ui.Text(string.format("Error: %s", tostring(err))):area(job.area):wrap(ui.Wrap.YES)
		)
	end

	local total_imgs = #scan.images
	if total_imgs == 0 then
		return render_folder_list(job, scan)
	end

	local pages = math.max(1, math.ceil(total_imgs / PER_PAGE))
	local skip = job.skip or 0
	if skip >= pages then
		return ya.emit("peek", { pages - 1, only_if = job.file.url, upper_bound = true })
	end
	local page = skip + 1
	local first_idx = skip * PER_PAGE + 1
	local last_idx = math.min(total_imgs, first_idx + PER_PAGE - 1)

	local page_imgs = {}
	for i = first_idx, last_idx do
		page_imgs[#page_imgs + 1] = scan.images[i]
	end

	-- Build top lines: for mixed folders show non-image entries above the image grid
	local non_imgs = {}
	for _, d in ipairs(scan.dirs) do
		non_imgs[#non_imgs + 1] = d
	end
	for _, f in ipairs(scan.others) do
		non_imgs[#non_imgs + 1] = f
	end

	local top_lines = {}
	local img_area = job.area

	if job.area.h >= 6 then
		if #non_imgs > 0 and job.area.h >= 10 then
			local max_list = math.min(#non_imgs, math.max(2, math.floor(job.area.h * 0.35)))
			local show_n = #non_imgs > max_list and (max_list - 1) or #non_imgs
			for i = 1, show_n do
				top_lines[#top_lines + 1] = format_entry_line(non_imgs[i], job.area.w)
			end
			if #non_imgs > max_list then
				local rem = #non_imgs - show_n
				top_lines[#top_lines + 1] = ui.Line(string.format("  … +%d more", rem)):style(ui.Style():dim())
			end
			top_lines[#top_lines + 1] = ui.Line("")
		end

		local hdr = image_header_text(scan, page, pages, first_idx, last_idx)
		if #non_imgs > 0 and job.area.h < 10 then
			hdr = string.format("%s · %d other", hdr, #non_imgs)
		end
		top_lines[#top_lines + 1] = ui.Line(hdr):style(ui.Style():dim())

		local top_h = #top_lines
		local img_y_off = top_h + 1
		if job.area.h > img_y_off + 2 then
			img_area = ui.Rect {
				x = job.area.x,
				y = job.area.y + img_y_off,
				w = job.area.w,
				h = job.area.h - img_y_off,
			}
		end
	end

	local img_url
	if #page_imgs == 1 then
		img_url = Url(page_imgs[1].path)
	else
		local cols, rows, cw, ch = grid_shape(#page_imgs, img_area)
		img_url = build_grid_image(job.file.url, page_imgs, cols, rows, cw, ch)
		if not img_url then
			img_url = Url(page_imgs[1].path)
		end
	end

	local delay = (rt and rt.preview and rt.preview.image_delay or 0) / 1000
	ya.sleep(math.max(0, delay + start - os.clock()))

	if #top_lines > 0 then
		local top_area = ui.Rect {
			x = job.area.x,
			y = job.area.y,
			w = job.area.w,
			h = math.min(#top_lines, job.area.h),
		}
		ya.preview_widget(job, ui.List(top_lines):area(top_area))
	end

	local _, show_err = ya.image_show(img_url, img_area)
	if show_err then
		ya.preview_widget(job, show_err)
	end
end

local emit_seek = ya.sync(function(_, delta, url, max_skip)
	local hovered = cx.active.current.hovered
	if not hovered or hovered.url ~= url then
		return
	end
	ya.emit("peek", {
		ya.clamp(0, cx.active.preview.skip + delta, max_skip),
		only_if = url,
	})
end)

function M:seek(job)
	local scan = scan_folder(job.file.url)
	if not scan then
		return
	end
	if #scan.images > 0 then
		local pages = math.max(1, math.ceil(#scan.images / PER_PAGE))
		local delta = job.units > 0 and 1 or -1
		emit_seek(delta, job.file.url, pages - 1)
	else
		local total = #scan.dirs + #scan.others
		local bound = math.max(0, total - job.area.h)
		local step = math.floor(job.units * job.area.h / 10)
		step = step == 0 and ya.clamp(-1, job.units, 1) or step
		emit_seek(step, job.file.url, bound)
	end
end

function M:preload(job)
	local scan = scan_folder(job.file.url)
	if not scan or #scan.images < 2 then
		return true
	end

	local page_imgs = {}
	for i = 1, math.min(#scan.images, PER_PAGE) do
		page_imgs[#page_imgs + 1] = scan.images[i]
	end
	local cols, rows, cw, ch = grid_shape(#page_imgs, nil)
	local ok = build_grid_image(job.file.url, page_imgs, cols, rows, cw, ch)
	return ok ~= nil
end

return M
