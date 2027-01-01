--- @since 26.9.1
-- Native zero-dependency, theme-aware Markdown previewer for Yazi.

local M = {}

local MAX_BYTES = 512 * 1024
local PYTHON = "/home/seb/.local/share/mise/installs/python/latest/bin/python3"
local THEME_JSON = (os.getenv("HOME") or "") .. "/.local/state/evoshell/theme.json"

local ST = {
	h1 = ui.Style():fg("cyan"):bold(),
	h2 = ui.Style():fg("blue"):bold(),
	h3 = ui.Style():fg("magenta"):bold(),
	h4 = ui.Style():fg("yellow"):bold(),
	bold = ui.Style():bold(),
	italic = ui.Style():italic(),
	bold_italic = ui.Style():bold():italic(),
	strike = ui.Style():dim():crossed(),
	code = ui.Style():fg("yellow"),
	link = ui.Style():fg("cyan"):underline(),
	link_bold = ui.Style():fg("cyan"):bold():underline(),
	img = ui.Style():fg("magenta"):dim(),
	bullet = ui.Style():fg("cyan"):bold(),
	check_on = ui.Style():fg("green"):bold(),
	check_off = ui.Style():fg("darkgray"),
	rule = ui.Style():fg("darkgray"),
	quote_bar = ui.Style():fg("cyan"):dim(),
	quote_txt = ui.Style():italic():dim(),
	code_frame = ui.Style():fg("darkgray"),
	code_lang = ui.Style():fg("blue"):bold(),
	code_body = ui.Style():fg("green"),
	code_comment = ui.Style():fg("darkgray"):italic(),
	tbl_border = ui.Style():fg("darkgray"),
	tbl_head = ui.Style():fg("cyan"):bold(),
	fm_key = ui.Style():fg("blue"):bold(),
	fm_val = ui.Style():dim(),
	plain = ui.Style(),
}

local function style_for(role)
	return ST[role] or ST.plain
end

local function utf8_len(s)
	local ok, n = pcall(utf8.len, s)
	if ok and n then
		return n
	end
	return #s
end

local function utf8_sub(s, max_chars)
	if max_chars <= 0 then
		return ""
	end
	if utf8_len(s) <= max_chars then
		return s
	end
	local count = 0
	local pos = 1
	local len = #s
	while pos <= len do
		local b = s:byte(pos)
		local step = 1
		if b >= 0xF0 then
			step = 4
		elseif b >= 0xE0 then
			step = 3
		elseif b >= 0xC0 then
			step = 2
		end
		if count + 1 > max_chars then
			return s:sub(1, pos - 1)
		end
		count = count + 1
		pos = pos + step
	end
	return s
end

local function pad_right(s, width)
	local n = utf8_len(s)
	if n >= width then
		return utf8_sub(s, width)
	end
	return s .. string.rep(" ", width - n)
end

local function trim(s)
	return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function merge_role(base, overlay)
	base = base or "plain"
	if overlay == "bold" then
		if base == "italic" or base == "bold_italic" then
			return "bold_italic"
		end
		if base == "link" or base == "link_bold" then
			return "link_bold"
		end
		if base == "plain" or base == "bold" then
			return "bold"
		end
		return base
	end
	if overlay == "italic" then
		if base == "bold" or base == "bold_italic" then
			return "bold_italic"
		end
		if base == "plain" or base == "italic" then
			return "italic"
		end
		return base
	end
	return overlay or base
end

-- Parse inline Markdown into a list of { text = str, role = str }.
local function parse_inline(text, base_role)
	base_role = base_role or "plain"
	local out = {}
	local i = 1
	local n = #text
	local buf = {}

	local function flush()
		if #buf > 0 then
			out[#out + 1] = { text = table.concat(buf), role = base_role }
			buf = {}
		end
	end

	while i <= n do
		local ch = text:sub(i, i)

		if ch == "\\" and i < n then
			buf[#buf + 1] = text:sub(i + 1, i + 1)
			i = i + 2

		elseif ch == "`" then
			local close = text:find("`", i + 1, true)
			if close then
				flush()
				out[#out + 1] = { text = text:sub(i + 1, close - 1), role = "code" }
				i = close + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		elseif ch == "[" and text:sub(i + 1, i + 2) == "![" then
			local cb = text:find("](", i + 3, true)
			local cp = cb and text:find(")", cb + 2, true)
			local href_end = cp and text:sub(cp + 1, cp + 2) == "](" and text:find(")", cp + 3, true)
			if cb and cp and href_end then
				flush()
				local alt = trim(text:sub(i + 3, cb - 1))
				out[#out + 1] = { text = alt ~= "" and alt or "image", role = "img" }
				i = href_end + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		elseif ch == "!" and text:sub(i + 1, i + 1) == "[" then
			local cb = text:find("](", i + 2, true)
			local cp = cb and text:find(")", cb + 2, true)
			if cb and cp then
				flush()
				local alt = trim(text:sub(i + 2, cb - 1))
				if alt == "" then
					alt = "image"
				end
				out[#out + 1] = { text = alt, role = "img" }
				i = cp + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		elseif ch == "[" then
			local cb = text:find("](", i + 1, true)
			local cp = cb and text:find(")", cb + 2, true)
			if cb and cp then
				flush()
				local label = text:sub(i + 1, cb - 1)
				if label:sub(1, 2) == "![" then
					local icb = label:find("](", 3, true)
					local alt = icb and trim(label:sub(3, icb - 1)) or "image"
					out[#out + 1] = { text = alt ~= "" and alt or "image", role = "img" }
				else
					local bold_lbl = label:match("^%*%*(.-)%*%*$")
					if bold_lbl then
						out[#out + 1] = { text = bold_lbl, role = "link_bold" }
					else
						local clean = label:gsub("`([^`]+)`", "%1")
						out[#out + 1] = { text = clean, role = "link" }
					end
				end
				i = cp + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		elseif ch == "~" and text:sub(i + 1, i + 1) == "~" then
			local close = text:find("~~", i + 2, true)
			if close then
				flush()
				out[#out + 1] = { text = text:sub(i + 2, close - 1), role = "strike" }
				i = close + 2
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		elseif (ch == "*" and text:sub(i + 1, i + 1) == "*") or (ch == "_" and text:sub(i + 1, i + 1) == "_") then
			local delim = ch .. ch
			local close = text:find(delim, i + 2, true)
			if close and close > i + 2 then
				flush()
				local inner = text:sub(i + 2, close - 1)
				local nested = parse_inline(inner, merge_role(base_role, "bold"))
				for _, seg in ipairs(nested) do
					out[#out + 1] = seg
				end
				i = close + 2
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		elseif ch == "*" then
			local close = text:find("*", i + 1, true)
			if close and close > i + 1 and text:sub(i + 1, i + 1) ~= " " then
				flush()
				out[#out + 1] = { text = text:sub(i + 1, close - 1), role = merge_role(base_role, "italic") }
				i = close + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		else
			buf[#buf + 1] = ch
			i = i + 1
		end
	end

	flush()
	return out
end

local function plain_text(md)
	local segs = parse_inline(md, "plain")
	local parts = {}
	for _, seg in ipairs(segs) do
		parts[#parts + 1] = seg.text
	end
	return table.concat(parts)
end

local function emit(out, painted, spans)
	local ui_spans = {}
	local paint = {}
	for _, span in ipairs(spans) do
		ui_spans[#ui_spans + 1] = ui.Span(span.text):style(style_for(span.role))
		paint[#paint + 1] = { span.role, span.text }
	end
	out[#out + 1] = ui.Line(ui_spans)
	painted[#painted + 1] = paint
end

local function emit_blank(out, painted)
	out[#out + 1] = ui.Line("")
	painted[#painted + 1] = {}
end

-- Word-wrap styled segments into lines with first-line and continuation prefixes.
local function wrap_segments(segs, width, first_prefix, cont_prefix)
	first_prefix = first_prefix or {}
	cont_prefix = cont_prefix or first_prefix

	local function prefix_width(pfx)
		local w = 0
		for _, s in ipairs(pfx) do
			w = w + utf8_len(s.text)
		end
		return w
	end

	local first_w = math.max(12, width - prefix_width(first_prefix))
	local cont_w = math.max(12, width - prefix_width(cont_prefix))

	local tokens = {}
	for _, seg in ipairs(segs) do
		local s = seg.text
		local pos = 1
		local len = #s
		while pos <= len do
			local ws_s, ws_e = s:find("^%s+", pos)
			if ws_s then
				tokens[#tokens + 1] = { text = " ", role = seg.role, space = true }
				pos = ws_e + 1
			else
				local wd_s, wd_e = s:find("^%S+", pos)
				if wd_s then
					tokens[#tokens + 1] = { text = s:sub(wd_s, wd_e), role = seg.role, space = false }
					pos = wd_e + 1
				else
					break
				end
			end
		end
	end

	local lines = {}
	local paints = {}
	local cur = {}
	local cur_w = 0
	local is_first = true

	local function start_line()
		local pfx = is_first and first_prefix or cont_prefix
		cur = {}
		for _, p in ipairs(pfx) do
			cur[#cur + 1] = { text = p.text, role = p.role }
		end
		cur_w = 0
	end

	local function finish_line()
		lines[#lines + 1] = cur
		is_first = false
		start_line()
	end

	start_line()
	for _, tok in ipairs(tokens) do
		local limit = is_first and first_w or cont_w
		local tw = utf8_len(tok.text)
		if tok.space then
			if cur_w > 0 and cur_w + 1 <= limit then
				cur[#cur + 1] = { text = " ", role = tok.role }
				cur_w = cur_w + 1
			end
		else
			if cur_w > 0 and cur_w + tw > limit then
				finish_line()
				limit = cont_w
			end
			if tw > limit then
				local rem = tok.text
				while utf8_len(rem) > 0 do
					local room = math.max(1, limit - cur_w)
					local chunk = utf8_sub(rem, room)
					cur[#cur + 1] = { text = chunk, role = tok.role }
					cur_w = cur_w + utf8_len(chunk)
					rem = rem:sub(#chunk + 1)
					if #rem > 0 then
						finish_line()
						limit = cont_w
					end
				end
			else
				cur[#cur + 1] = { text = tok.text, role = tok.role }
				cur_w = cur_w + tw
			end
		end
	end

	if cur_w > 0 or #lines == 0 then
		lines[#lines + 1] = cur
	end
	for _, spans in ipairs(lines) do
		local paint = {}
		for _, span in ipairs(spans) do
			paint[#paint + 1] = { span.role, span.text }
		end
		paints[#paints + 1] = paint
	end
	return lines, paints
end

local function emit_wrapped(out, painted, segs, width, first_prefix, cont_prefix)
	local lines, paints = wrap_segments(segs, width, first_prefix, cont_prefix)
	for i, spans in ipairs(lines) do
		emit(out, painted, spans)
		painted[#painted] = paints[i]
	end
end

local function is_table_line(line)
	local t = trim(line)
	return t:sub(1, 1) == "|" and t:sub(-1) == "|" and #t >= 3
end

local function is_table_sep(line)
	local t = trim(line)
	if not is_table_line(t) then
		return false
	end
	local inner = t:sub(2, -2)
	return inner:match("^[%s|%-%:]+$") ~= nil and inner:find("-", 1, true) ~= nil
end

local function split_table_cells(line)
	local t = trim(line)
	if t:sub(1, 1) == "|" then
		t = t:sub(2)
	end
	if t:sub(-1) == "|" then
		t = t:sub(1, -2)
	end
	local cells = {}
	local start = 1
	while true do
		local bar = t:find("|", start, true)
		if not bar then
			cells[#cells + 1] = trim(t:sub(start))
			break
		end
		cells[#cells + 1] = trim(t:sub(start, bar - 1))
		start = bar + 1
	end
	return cells
end

local function render_table(raw_rows, width, out, painted)
	local rows = {}
	local has_header = false
	local ncols = 0

	for idx, raw in ipairs(raw_rows) do
		if idx == 2 and is_table_sep(raw) then
			has_header = true
		elseif not is_table_sep(raw) then
			local cells = split_table_cells(raw)
			if #cells > ncols then
				ncols = #cells
			end
			rows[#rows + 1] = cells
		end
	end
	if ncols == 0 or #rows == 0 then
		return
	end

	local col_w = {}
	for c = 1, ncols do
		col_w[c] = 3
	end
	for _, r in ipairs(rows) do
		for c = 1, ncols do
			local txt = plain_text(r[c] or "")
			local w = utf8_len(txt)
			if w > col_w[c] then
				col_w[c] = w
			end
		end
	end

	local overhead = ncols * 3 + 1
	local avail = math.max(ncols * 4, width - overhead)
	local total = 0
	for c = 1, ncols do
		total = total + col_w[c]
	end
	while total > avail do
		local max_c = 1
		for c = 2, ncols do
			if col_w[c] > col_w[max_c] then
				max_c = c
			end
		end
		if col_w[max_c] <= 4 then
			break
		end
		col_w[max_c] = col_w[max_c] - 1
		total = total - 1
	end

	local function make_rule(left, mid, right)
		local parts = { left }
		for c = 1, ncols do
			parts[#parts + 1] = string.rep("─", col_w[c] + 2)
			parts[#parts + 1] = (c < ncols) and mid or right
		end
		emit(out, painted, { { text = table.concat(parts), role = "tbl_border" } })
	end

	make_rule("╭", "┬", "╮")
	for r_idx, r in ipairs(rows) do
		local spans = { { text = "│ ", role = "tbl_border" } }
		local cell_role = (r_idx == 1 and has_header) and "tbl_head" or "plain"
		for c = 1, ncols do
			local txt = plain_text(r[c] or "")
			local fit = pad_right(utf8_len(txt) > col_w[c] and (utf8_sub(txt, math.max(1, col_w[c] - 1)) .. "…") or txt, col_w[c])
			spans[#spans + 1] = { text = fit, role = cell_role }
			spans[#spans + 1] = { text = c < ncols and " │ " or " │", role = "tbl_border" }
		end
		emit(out, painted, spans)
		if r_idx == 1 and has_header and #rows > 1 then
			make_rule("├", "┼", "┤")
		end
	end
	make_rule("╰", "┴", "╯")
end

local IMAGE_EXT = {
	png = true, jpg = true, jpeg = true, webp = true, gif = true,
	bmp = true, jxl = true, avif = true, tif = true, tiff = true,
}

local function dirname(path)
	return path:match("^(.*)/[^/]+$") or "."
end

local function urldecode(s)
	return (s:gsub("%%(%x%x)", function(hex)
		return string.char(tonumber(hex, 16))
	end))
end

local function strip_image_target(url)
	url = trim(url or "")
	local path = url:match("^(.-)%s+\".*\"$") or url:match("^(.-)%s+'.*'$") or url
	if path:sub(1, 1) == "<" and path:sub(-1) == ">" then
		path = path:sub(2, -2)
	end
	return urldecode(trim(path))
end

local function parse_block_image(line)
	local t = trim(line)
	local alt, url
	if t:sub(1, 3) == "[![" then
		local cb = t:find("](", 4, true)
		local cp = cb and t:find(")", cb + 2, true)
		if not (cb and cp and t:sub(cp + 1, cp + 2) == "](") then
			return nil
		end
		local href_end = t:find(")", cp + 3, true)
		if not href_end or href_end ~= #t then
			return nil
		end
		alt = trim(t:sub(4, cb - 1))
		url = t:sub(cb + 2, cp - 1)
	elseif t:sub(1, 2) == "![" then
		local cb = t:find("](", 3, true)
		local cp = cb and t:find(")", cb + 2, true)
		if not (cb and cp and cp == #t) then
			return nil
		end
		alt = trim(t:sub(3, cb - 1))
		url = t:sub(cb + 2, cp - 1)
	else
		return nil
	end
	return alt, strip_image_target(url)
end

local function resolve_image(md_path, url)
	if not url or url == "" or url:match("^%a[%w+.-]*:") then
		return nil
	end
	local path = url
	if path:sub(1, 1) ~= "/" then
		path = dirname(md_path) .. "/" .. path
	end
	local ext = path:match("%.([^./]+)$")
	if not ext or not IMAGE_EXT[ext:lower()] then
		return nil
	end
	if not fs.cha(Url(path)) then
		return nil
	end
	return path
end

local function cell_size()
	local cw, ch = rt.term.cell_size()
	if not cw or not ch or cw <= 0 or ch <= 0 then
		return 10, 20
	end
	return cw, ch
end

local function image_rows(path, cols)
	local info = ya.image_info(Url(path))
	if not info or not info.w or not info.h or info.w < 1 or info.h < 1 then
		return nil
	end
	local cw, ch = cell_size()
	local scale = math.min(1, (cols * cw) / info.w)
	local rows = math.max(1, math.ceil((info.h * scale) / ch))
	return rows, info
end

local function cache_dir()
	local base = os.getenv("XDG_CACHE_HOME")
	if not base or base == "" then
		base = (os.getenv("HOME") or "/tmp") .. "/.cache"
	end
	return base .. "/yazi/markdown-images"
end

local function ensure_clear_png()
	local dir = cache_dir()
	local path = dir .. "/clear.png"
	if fs.cha(Url(path)) then
		return path
	end
	fs.create("dir_all", Url(dir))
	local output = Command("ffmpeg"):arg({
		"-y", "-v", "error",
		"-f", "lavfi", "-i", "color=c=black@0.0:s=8x8,format=rgba",
		"-frames:v", "1", path,
	}):output()
	if output and output.status.success and fs.cha(Url(path)) then
		return path
	end
	return nil
end

local function show_clear(job)
	local path = ensure_clear_png()
	if path then
		ya.image_show(Url(path), ui.Rect { x = job.area.x, y = job.area.y, w = 1, h = 1 })
	end
end

local function mtime_of(path)
	local cha = fs.cha(Url(path))
	if not cha then
		return 0
	end
	return cha.mtime or 0
end

local function plugin_dir()
	local home = os.getenv("YAZI_CONFIG_HOME")
	if not home or home == "" then
		home = (os.getenv("HOME") or "") .. "/.config/yazi"
	end
	return home .. "/plugins/markdown.yazi"
end

local function json_escape(s)
	s = tostring(s or "")
	s = s:gsub("\\", "\\\\")
	s = s:gsub("\"", "\\\"")
	s = s:gsub("\n", "\\n")
	s = s:gsub("\r", "\\r")
	s = s:gsub("\t", "\\t")
	s = s:gsub("[%z\1-\31]", function(c)
		return string.format("\\u%04x", c:byte())
	end)
	return "\"" .. s .. "\""
end

local function write_paint_spec(path, spec)
	local lines = { "{" }
	lines[#lines + 1] = string.format("\"pane_w\":%d,", spec.pane_w)
	lines[#lines + 1] = string.format("\"pane_h\":%d,", spec.pane_h)
	lines[#lines + 1] = string.format("\"cell_w\":%.4f,", spec.cell_w)
	lines[#lines + 1] = string.format("\"cell_h\":%.4f,", spec.cell_h)
	lines[#lines + 1] = "\"theme\":" .. json_escape(spec.theme) .. ","
	lines[#lines + 1] = "\"lines\":["
	for i, spans in ipairs(spec.lines) do
		local parts = {}
		for _, span in ipairs(spans) do
			parts[#parts + 1] = "[" .. json_escape(span[1]) .. "," .. json_escape(span[2]) .. "]"
		end
		local comma = i < #spec.lines and "," or ""
		lines[#lines + 1] = "[" .. table.concat(parts, ",") .. "]" .. comma
	end
	lines[#lines + 1] = "],"
	lines[#lines + 1] = "\"images\":["
	for i, img in ipairs(spec.images) do
		local comma = i < #spec.images and "," or ""
		lines[#lines + 1] = string.format(
			"{\"path\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,\"cw\":%d,\"ch\":%d}%s",
			json_escape(img.path), img.x, img.y, img.w, img.h, img.cx, img.cy, img.cw, img.ch, comma
		)
	end
	lines[#lines + 1] = "]}"
	local f = io.open(path, "w")
	if not f then
		return false
	end
	f:write(table.concat(lines, "\n"))
	f:close()
	return true
end

-- Yazi shows one preview image, and a transparent overlay hides the text.
-- Paint the visible rows and image crops into one opaque pane instead.
local function preview_token_path()
	return cache_dir() .. "/current"
end

local function set_preview_token(token)
	fs.create("dir_all", Url(cache_dir()))
	local f = io.open(preview_token_path(), "w")
	if not f then
		return
	end
	f:write(token)
	f:close()
end

local function preview_is_current(token)
	local f = io.open(preview_token_path(), "r")
	if not f then
		return true
	end
	local cur = f:read("*a") or ""
	f:close()
	return cur == token
end

local function show_painted_preview(job, painted, images, skip, md_path, spec_token, shown)
	local cw, ch = cell_size()
	local pane_w = math.max(1, math.floor(job.area.w * cw + 0.5))
	local pane_h = math.max(1, math.floor(job.area.h * ch + 0.5))
	local view_top = skip + 1
	local view_bottom = skip + job.area.h
	local placements = {}
	local visible = {}
	for idx = skip + 1, math.min(#painted, skip + job.area.h) do
		visible[#visible + 1] = painted[idx] or {}
	end

	local sig = {
		"paint-v2",
		md_path or "",
		tostring(skip),
		tostring(job.area.w),
		tostring(job.area.h),
		tostring(cw),
		tostring(ch),
		tostring(mtime_of(md_path or "")),
		tostring(mtime_of(THEME_JSON)),
		tostring(mtime_of(plugin_dir() .. "/paint.py")),
	}

	for _, img in ipairs(images) do
		local first = img.line
		local last = img.line + img.rows - 1
		if last >= view_top and first <= view_bottom and img.w and img.h then
			local scale = math.min(1, pane_w / img.w)
			local draw_w = math.max(1, math.floor(img.w * scale + 0.5))
			local draw_h = math.max(1, math.floor(img.h * scale + 0.5))
			local dest_y = math.floor((img.line - 1 - skip) * ch + 0.5)
			local src_y = 0
			local paste_y = dest_y
			local crop_h = draw_h
			if paste_y < 0 then
				src_y = -paste_y
				crop_h = crop_h - src_y
				paste_y = 0
			end
			if paste_y + crop_h > pane_h then
				crop_h = pane_h - paste_y
			end
			if crop_h > 0 and src_y < draw_h then
				placements[#placements + 1] = {
					path = img.path,
					x = 0,
					y = paste_y,
					w = draw_w,
					h = draw_h,
					cx = 0,
					cy = src_y,
					cw = draw_w,
					ch = crop_h,
				}
				sig[#sig + 1] = img.path .. "@" .. tostring(mtime_of(img.path))
			end
		end
	end

	local dir = cache_dir()
	fs.create("dir_all", Url(dir))
	local hash = ya.hash(table.concat(sig, "\0"))
	local out = dir .. "/" .. hash .. ".png"
	if not fs.cha(Url(out)) then
		local script = plugin_dir() .. "/paint.py"
		if not fs.cha(Url(PYTHON)) or not fs.cha(Url(script)) then
			return false
		end
		local spec_path = dir .. "/" .. hash .. ".json"
		local ok = write_paint_spec(spec_path, {
			pane_w = pane_w,
			pane_h = pane_h,
			cell_w = cw,
			cell_h = ch,
			theme = THEME_JSON,
			lines = visible,
			images = placements,
		})
		if not ok then
			return false
		end
		local tmp = out .. ".tmp.png"
		local output = Command(PYTHON):arg({ script, spec_path, tmp }):output()
		if spec_token and not preview_is_current(spec_token) then
			return true
		end
		if not (output and output.status.success and fs.cha(Url(tmp))) then
			return false
		end
		fs.rename(Url(tmp), Url(out))
		if not fs.cha(Url(out)) then
			return false
		end
	end

	if spec_token and not preview_is_current(spec_token) then
		return true
	end
	-- image_show needs the preview surface from the text widget, but drawing
	-- that widget before the new frame is ready leaves the previous image mixed
	-- with the newly scrolled text.
	if shown then
		ya.preview_widget(job, ui.Text(shown):area(job.area))
	end
	ya.image_show(Url(out), job.area)
	return true
end

local function render_markdown(content, width, md_path)
	width = math.max(24, width or 80)
	local images = {}
	local raw_lines = {}
	for line in (content .. "\n"):gmatch("([^\r\n]*)\r?\n") do
		raw_lines[#raw_lines + 1] = line
	end
	if #raw_lines > 0 and raw_lines[#raw_lines] == "" then
		raw_lines[#raw_lines] = nil
	end

	local out = {}
	local painted = {}
	local i = 1
	local total = #raw_lines

	if total >= 3 and trim(raw_lines[1]) == "---" then
		local fm_end = nil
		for j = 2, math.min(total, 40) do
			if trim(raw_lines[j]) == "---" then
				fm_end = j
				break
			end
		end
		if fm_end then
			for j = 2, fm_end - 1 do
				local k, v = raw_lines[j]:match("^([%w_%-%s]+):%s*(.*)$")
				if k then
					emit(out, painted, {
						{ text = trim(k) .. ": ", role = "fm_key" },
						{ text = utf8_sub(trim(v), math.max(8, width - #k - 3)), role = "fm_val" },
					})
				end
			end
			emit(out, painted, { { text = string.rep("─", width), role = "rule" } })
			emit_blank(out, painted)
			i = fm_end + 1
		end
	end

	local in_code = false
	local code_fence_char = "`"
	local code_w = math.max(16, width - 3)

	while i <= total do
		local line = raw_lines[i]

		if in_code then
			local trimmed = trim(line)
			if trimmed:sub(1, 3) == string.rep(code_fence_char, 3) then
				in_code = false
				emit(out, painted, { { text = "╰" .. string.rep("─", math.max(4, width - 2)), role = "code_frame" } })
			else
				local expanded = line:gsub("\t", "    ")
				local clipped = utf8_sub(expanded, code_w)
				local trimmed_exp = trim(expanded)
				local is_comment = trimmed_exp:sub(1, 1) == "#" or trimmed_exp:sub(1, 2) == "//" or trimmed_exp:sub(1, 2) == "--"
				emit(out, painted, {
					{ text = "│ ", role = "code_frame" },
					{ text = clipped, role = is_comment and "code_comment" or "code_body" },
				})
			end
			i = i + 1

		elseif line:match("^%s*```") or line:match("^%s*~~~") then
			local fence, lang = line:match("^%s*([`~])[`~][`~]+%s*(.*)$")
			in_code = true
			code_fence_char = fence or "`"
			lang = trim(lang or "")
			if lang ~= "" then
				local fill = math.max(2, width - utf8_len(lang) - 5)
				emit(out, painted, {
					{ text = "╭─ ", role = "code_frame" },
					{ text = lang, role = "code_lang" },
					{ text = " " .. string.rep("─", fill), role = "code_frame" },
				})
			else
				emit(out, painted, { { text = "╭" .. string.rep("─", math.max(4, width - 2)), role = "code_frame" } })
			end
			i = i + 1

		elseif trim(line) == "" then
			if #out > 0 then
				emit_blank(out, painted)
			end
			i = i + 1

		elseif line:match("^%s*%-%-%-+%s*$") or line:match("^%s*%*%*%*+%s*$") or line:match("^%s*___+%s*$") then
			emit(out, painted, { { text = string.rep("─", width), role = "rule" } })
			i = i + 1

		elseif line:match("^%s*#+%s+") then
			local hashes, body = line:match("^%s*(#+)%s+(.*)$")
			local lvl = #hashes
			local hrole = lvl == 1 and "h1" or (lvl == 2 and "h2" or (lvl == 3 and "h3" or "h4"))
			local pfx = lvl == 1 and {} or { { text = "▎ ", role = hrole } }
			emit_wrapped(out, painted, parse_inline(trim(body), hrole), width, pfx, pfx)
			if lvl == 1 then
				emit(out, painted, { { text = string.rep("━", math.min(width, utf8_len(plain_text(trim(body))) + 2)), role = "h1" } })
			end
			i = i + 1

		elseif is_table_line(line) and i + 1 <= total and is_table_line(raw_lines[i + 1]) then
			local trows = {}
			while i <= total and is_table_line(raw_lines[i]) do
				trows[#trows + 1] = raw_lines[i]
				i = i + 1
			end
			render_table(trows, width, out, painted)

		elseif line:match("^%s*>") then
			local body = line:gsub("^%s*>%s?", "")
			local pfx = { { text = "│ ", role = "quote_bar" } }
			emit_wrapped(out, painted, parse_inline(body, "quote_txt"), width, pfx, pfx)
			i = i + 1

		elseif line:match("^%s*[%-%*%+]%s+%[[ xX]%]%s+") then
			local indent, mark, body = line:match("^(%s*)[%-%*%+]%s+%[([ xX])%]%s+(.*)$")
			local pad = string.rep(" ", #indent)
			local checked = mark ~= " "
			local pfx = {
				{ text = pad, role = "plain" },
				{ text = checked and "☑ " or "☐ ", role = checked and "check_on" or "check_off" },
			}
			local cont = { { text = pad .. "  ", role = "plain" } }
			emit_wrapped(out, painted, parse_inline(body, checked and "strike" or "plain"), width, pfx, cont)
			i = i + 1

		elseif line:match("^%s*[%-%*%+]%s+") then
			local indent, body = line:match("^(%s*)[%-%*%+]%s+(.*)$")
			local pad = string.rep(" ", #indent)
			local pfx = {
				{ text = pad, role = "plain" },
				{ text = "• ", role = "bullet" },
			}
			local cont = { { text = pad .. "  ", role = "plain" } }
			emit_wrapped(out, painted, parse_inline(body, "plain"), width, pfx, cont)
			i = i + 1

		elseif line:match("^%s*%d+[%.%)]%s+") then
			local indent, num, body = line:match("^(%s*)(%d+[%.%)])%s+(.*)$")
			local pad = string.rep(" ", #indent)
			local pfx = {
				{ text = pad, role = "plain" },
				{ text = num .. " ", role = "bullet" },
			}
			local cont = { { text = pad .. string.rep(" ", #num + 1), role = "plain" } }
			emit_wrapped(out, painted, parse_inline(body, "plain"), width, pfx, cont)
			i = i + 1

		else
			local alt, url = parse_block_image(line)
			if alt and md_path then
				local img_path = resolve_image(md_path, url)
				local rows, info
				if img_path then
					rows, info = image_rows(img_path, width)
				end
				if rows then
					images[#images + 1] = {
						line = #out + 1,
						rows = rows,
						path = img_path,
						w = info.w,
						h = info.h,
					}
					for _ = 1, rows do
						emit_blank(out, painted)
					end
				else
					local label = alt ~= "" and alt or "image"
					emit(out, painted, { { text = label, role = "img" } })
				end
			else
				emit_wrapped(out, painted, parse_inline(line, "plain"), width, {}, {})
			end
			i = i + 1
		end
	end

	if in_code then
		emit(out, painted, { { text = "╰" .. string.rep("─", math.max(4, width - 2)), role = "code_frame" } })
	end

	return out, images, painted
end

function M:peek(job)
	local path = tostring(job.file.path)
	local f, err = io.open(path, "r")
	if not f then
		return ya.preview_widget(job, ui.Text(err or "Cannot read markdown file"):area(job.area):wrap(ui.Wrap.YES))
	end
	local content = f:read(MAX_BYTES) or ""
	f:close()

	local lines, images, painted = render_markdown(content, job.area.w, path)
	local skip = job.skip or 0
	if skip > 0 and skip >= #lines then
		return ya.emit("peek", {
			math.max(0, #lines - job.area.h),
			only_if = job.file.url,
			upper_bound = true,
		})
	end

	local shown = {}
	for idx = skip + 1, math.min(#lines, skip + job.area.h) do
		shown[#shown + 1] = lines[idx]
	end
	if images and #images > 0 then
		-- Keep the previous painted frame until the next one is ready.
		-- Redrawing the text widget first leaves old image pixels mixed with new text.
		local token = table.concat({ path, tostring(skip), tostring(job.area.w), tostring(job.area.h) }, "\0")
		set_preview_token(token)
		if not show_painted_preview(job, painted or {}, images, skip, path, token, shown) then
			if preview_is_current(token) then
				ya.preview_widget(job, ui.Text(shown):area(job.area))
				show_clear(job)
			end
		end
	else
		ya.preview_widget(job, ui.Text(shown):area(job.area))
		show_clear(job)
	end
end

function M:seek(job)
	local hovered = cx.active.current.hovered
	if not hovered or hovered.url ~= job.file.url then
		return
	end
	local step = math.floor(job.units * job.area.h / 10)
	step = step == 0 and ya.clamp(-1, job.units, 1) or step
	ya.emit("peek", {
		math.max(0, cx.active.preview.skip + step),
		only_if = job.file.url,
	})
end

return M
