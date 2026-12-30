--- @since 26.9.1
-- Native zero-dependency, theme-aware Markdown previewer for Yazi.

local M = {}

local MAX_BYTES = 512 * 1024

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

local function merge_style(base, overlay)
	if not base or base == ST.plain then
		return overlay
	end
	return base:patch(overlay)
end

-- Parse inline Markdown into a list of { text = str, style = ui.Style }.
local function parse_inline(text, base_style)
	base_style = base_style or ST.plain
	local out = {}
	local i = 1
	local n = #text
	local buf = {}

	local function flush()
		if #buf > 0 then
			out[#out + 1] = { text = table.concat(buf), style = base_style }
			buf = {}
		end
	end

	while i <= n do
		local ch = text:sub(i, i)

		-- Backslash escape
		if ch == "\\" and i < n then
			buf[#buf + 1] = text:sub(i + 1, i + 1)
			i = i + 2

		-- Inline code `...`
		elseif ch == "`" then
			local close = text:find("`", i + 1, true)
			if close then
				flush()
				out[#out + 1] = { text = text:sub(i + 1, close - 1), style = merge_style(base_style, ST.code) }
				i = close + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		-- Image ![alt](url)
		elseif ch == "!" and text:sub(i + 1, i + 1) == "[" then
			local cb = text:find("](", i + 2, true)
			local cp = cb and text:find(")", cb + 2, true)
			if cb and cp then
				flush()
				local alt = trim(text:sub(i + 2, cb - 1))
				if alt == "" then
					alt = "image"
				end
				out[#out + 1] = { text = "󰋩 " .. alt, style = ST.img }
				i = cp + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		-- Link [label](url)
		elseif ch == "[" then
			local cb = text:find("](", i + 1, true)
			local cp = cb and text:find(")", cb + 2, true)
			if cb and cp then
				flush()
				local label = text:sub(i + 1, cb - 1)
				-- Handle nested ![img](...) inside linked badges: [![alt](img)](url)
				if label:sub(1, 2) == "![" then
					local icb = label:find("](", 3, true)
					local alt = icb and trim(label:sub(3, icb - 1)) or "image"
					out[#out + 1] = { text = "󰋩 " .. (alt ~= "" and alt or "image"), style = ST.img }
				else
					local bold_lbl = label:match("^%*%*(.-)%*%*$")
					if bold_lbl then
						out[#out + 1] = { text = bold_lbl, style = ST.link_bold }
					else
						local clean = label:gsub("`([^`]+)`", "%1")
						out[#out + 1] = { text = clean, style = ST.link }
					end
				end
				i = cp + 1
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		-- Strikethrough ~~...~~
		elseif ch == "~" and text:sub(i + 1, i + 1) == "~" then
			local close = text:find("~~", i + 2, true)
			if close then
				flush()
				out[#out + 1] = { text = text:sub(i + 2, close - 1), style = ST.strike }
				i = close + 2
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		-- Bold **...** or __...__
		elseif (ch == "*" and text:sub(i + 1, i + 1) == "*") or (ch == "_" and text:sub(i + 1, i + 1) == "_") then
			local delim = ch .. ch
			local close = text:find(delim, i + 2, true)
			if close and close > i + 2 then
				flush()
				local inner = text:sub(i + 2, close - 1)
				local nested = parse_inline(inner, merge_style(base_style, ST.bold))
				for _, seg in ipairs(nested) do
					out[#out + 1] = seg
				end
				i = close + 2
			else
				buf[#buf + 1] = ch
				i = i + 1
			end

		-- Italic *...* (avoid breaking snake_case on single _)
		elseif ch == "*" then
			local close = text:find("*", i + 1, true)
			if close and close > i + 1 and text:sub(i + 1, i + 1) ~= " " then
				flush()
				out[#out + 1] = { text = text:sub(i + 1, close - 1), style = merge_style(base_style, ST.italic) }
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
	local segs = parse_inline(md, ST.plain)
	local parts = {}
	for _, seg in ipairs(segs) do
		parts[#parts + 1] = seg.text
	end
	return table.concat(parts)
end

-- Word-wrap styled segments into ui.Line list with first-line and continuation prefixes.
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

	-- Tokenize segments into words & spaces while preserving styles
	local tokens = {}
	for _, seg in ipairs(segs) do
		local s = seg.text
		local pos = 1
		local len = #s
		while pos <= len do
			local ws_s, ws_e = s:find("^%s+", pos)
			if ws_s then
				tokens[#tokens + 1] = { text = " ", style = seg.style, space = true }
				pos = ws_e + 1
			else
				local wd_s, wd_e = s:find("^%S+", pos)
				if wd_s then
					tokens[#tokens + 1] = { text = s:sub(wd_s, wd_e), style = seg.style, space = false }
					pos = wd_e + 1
				else
					break
				end
			end
		end
	end

	local result = {}
	local cur = {}
	local cur_w = 0
	local is_first = true

	local function start_line()
		local pfx = is_first and first_prefix or cont_prefix
		cur = {}
		for _, p in ipairs(pfx) do
			cur[#cur + 1] = ui.Span(p.text):style(p.style)
		end
		cur_w = 0
	end

	local function finish_line()
		result[#result + 1] = ui.Line(cur)
		is_first = false
		start_line()
	end

	start_line()
	for _, tok in ipairs(tokens) do
		local limit = is_first and first_w or cont_w
		local tw = utf8_len(tok.text)
		if tok.space then
			if cur_w > 0 and cur_w + 1 <= limit then
				cur[#cur + 1] = ui.Span(" "):style(tok.style)
				cur_w = cur_w + 1
			end
		else
			if cur_w > 0 and cur_w + tw > limit then
				finish_line()
				limit = cont_w
			end
			if tw > limit then
				-- Hard-split overly long token (e.g. long URL/path)
				local rem = tok.text
				while utf8_len(rem) > 0 do
					local room = math.max(1, limit - cur_w)
					local chunk = utf8_sub(rem, room)
					cur[#cur + 1] = ui.Span(chunk):style(tok.style)
					cur_w = cur_w + utf8_len(chunk)
					rem = rem:sub(#chunk + 1)
					if #rem > 0 then
						finish_line()
						limit = cont_w
					end
				end
			else
				cur[#cur + 1] = ui.Span(tok.text):style(tok.style)
				cur_w = cur_w + tw
			end
		end
	end

	if cur_w > 0 or #result == 0 then
		result[#result + 1] = ui.Line(cur)
	end
	return result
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

local function render_table(raw_rows, width, out)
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

	-- Shrink widest columns if total exceeds pane width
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
		return ui.Line(ui.Span(table.concat(parts)):style(ST.tbl_border))
	end

	out[#out + 1] = make_rule("╭", "┬", "╮")
	for r_idx, r in ipairs(rows) do
		local spans = { ui.Span("│ "):style(ST.tbl_border) }
		local cell_style = (r_idx == 1 and has_header) and ST.tbl_head or ST.plain
		for c = 1, ncols do
			local txt = plain_text(r[c] or "")
			local fit = pad_right(utf8_len(txt) > col_w[c] and (utf8_sub(txt, math.max(1, col_w[c] - 1)) .. "…") or txt, col_w[c])
			spans[#spans + 1] = ui.Span(fit):style(cell_style)
			spans[#spans + 1] = ui.Span(c < ncols and " │ " or " │"):style(ST.tbl_border)
		end
		out[#out + 1] = ui.Line(spans)
		if r_idx == 1 and has_header and #rows > 1 then
			out[#out + 1] = make_rule("├", "┼", "┤")
		end
	end
	out[#out + 1] = make_rule("╰", "┴", "╯")
end

local function render_markdown(content, width)
	width = math.max(24, width or 80)
	local raw_lines = {}
	for line in (content .. "\n"):gmatch("([^\r\n]*)\r?\n") do
		raw_lines[#raw_lines + 1] = line
	end
	-- Drop trailing empty line caused by final newline
	if #raw_lines > 0 and raw_lines[#raw_lines] == "" then
		raw_lines[#raw_lines] = nil
	end

	local out = {}
	local i = 1
	local total = #raw_lines

	-- Optional YAML frontmatter at top of file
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
					out[#out + 1] = ui.Line {
						ui.Span(trim(k) .. ": "):style(ST.fm_key),
						ui.Span(utf8_sub(trim(v), math.max(8, width - #k - 3))):style(ST.fm_val),
					}
				end
			end
			out[#out + 1] = ui.Line(ui.Span(string.rep("─", width)):style(ST.rule))
			out[#out + 1] = ui.Line("")
			i = fm_end + 1
		end
	end

	local in_code = false
	local code_fence_char = "`"
	local code_w = math.max(16, width - 3)

	while i <= total do
		local line = raw_lines[i]

		-- Inside fenced code block
		if in_code then
			local trimmed = trim(line)
			if trimmed:sub(1, 3) == string.rep(code_fence_char, 3) then
				in_code = false
				out[#out + 1] = ui.Line(ui.Span("╰" .. string.rep("─", math.max(4, width - 2))):style(ST.code_frame))
			else
				local expanded = line:gsub("\t", "    ")
				local clipped = utf8_sub(expanded, code_w)
				local is_comment = trim(expanded):sub(1, 1) == "#" or trim(expanded):sub(1, 2) == "//" or trim(expanded):sub(1, 2) == "--"
				out[#out + 1] = ui.Line {
					ui.Span("│ "):style(ST.code_frame),
					ui.Span(clipped):style(is_comment and ST.code_comment or ST.code_body),
				}
			end
			i = i + 1

		-- Open fenced code block
		elseif line:match("^%s*```") or line:match("^%s*~~~") then
			local fence, lang = line:match("^%s*([`~])[`~][`~]+%s*(.*)$")
			in_code = true
			code_fence_char = fence or "`"
			lang = trim(lang or "")
			if lang ~= "" then
				local fill = math.max(2, width - utf8_len(lang) - 5)
				out[#out + 1] = ui.Line {
					ui.Span("╭─ "):style(ST.code_frame),
					ui.Span(lang):style(ST.code_lang),
					ui.Span(" " .. string.rep("─", fill)):style(ST.code_frame),
				}
			else
				out[#out + 1] = ui.Line(ui.Span("╭" .. string.rep("─", math.max(4, width - 2))):style(ST.code_frame))
			end
			i = i + 1

		-- Blank line (collapse consecutive blank lines)
		elseif trim(line) == "" then
			if #out > 0 then
				out[#out + 1] = ui.Line("")
			end
			i = i + 1

		-- Horizontal rule
		elseif line:match("^%s*%-%-%-+%s*$") or line:match("^%s*%*%*%*+%s*$") or line:match("^%s*___+%s*$") then
			out[#out + 1] = ui.Line(ui.Span(string.rep("─", width)):style(ST.rule))
			i = i + 1

		-- Heading
		elseif line:match("^%s*#+%s+") then
			local hashes, body = line:match("^%s*(#+)%s+(.*)$")
			local lvl = #hashes
			local hstyle = lvl == 1 and ST.h1 or (lvl == 2 and ST.h2 or (lvl == 3 and ST.h3 or ST.h4))
			local pfx = lvl == 1 and {} or { { text = string.rep("▎", 1) .. " ", style = hstyle } }
			local wrapped = wrap_segments(parse_inline(trim(body), hstyle), width, pfx, pfx)
			for _, wl in ipairs(wrapped) do
				out[#out + 1] = wl
			end
			if lvl == 1 then
				out[#out + 1] = ui.Line(ui.Span(string.rep("━", math.min(width, utf8_len(plain_text(trim(body))) + 2))):style(ST.h1))
			end
			i = i + 1

		-- Markdown table block
		elseif is_table_line(line) and i + 1 <= total and is_table_line(raw_lines[i + 1]) then
			local trows = {}
			while i <= total and is_table_line(raw_lines[i]) do
				trows[#trows + 1] = raw_lines[i]
				i = i + 1
			end
			render_table(trows, width, out)

		-- Blockquote
		elseif line:match("^%s*>") then
			local body = line:gsub("^%s*>%s?", "")
			local pfx = { { text = "│ ", style = ST.quote_bar } }
			local wrapped = wrap_segments(parse_inline(body, ST.quote_txt), width, pfx, pfx)
			for _, wl in ipairs(wrapped) do
				out[#out + 1] = wl
			end
			i = i + 1

		-- Task list item: - [ ] / - [x]
		elseif line:match("^%s*[%-%*%+]%s+%[[ xX]%]%s+") then
			local indent, mark, body = line:match("^(%s*)[%-%*%+]%s+%[([ xX])%]%s+(.*)$")
			local pad = string.rep(" ", #indent)
			local checked = mark ~= " "
			local pfx = {
				{ text = pad, style = ST.plain },
				{ text = checked and "☑ " or "☐ ", style = checked and ST.check_on or ST.check_off },
			}
			local cont = { { text = pad .. "  ", style = ST.plain } }
			local wrapped = wrap_segments(parse_inline(body, checked and ST.strike or ST.plain), width, pfx, cont)
			for _, wl in ipairs(wrapped) do
				out[#out + 1] = wl
			end
			i = i + 1

		-- Unordered list item: - / * / +
		elseif line:match("^%s*[%-%*%+]%s+") then
			local indent, body = line:match("^(%s*)[%-%*%+]%s+(.*)$")
			local pad = string.rep(" ", #indent)
			local pfx = {
				{ text = pad, style = ST.plain },
				{ text = "• ", style = ST.bullet },
			}
			local cont = { { text = pad .. "  ", style = ST.plain } }
			local wrapped = wrap_segments(parse_inline(body, ST.plain), width, pfx, cont)
			for _, wl in ipairs(wrapped) do
				out[#out + 1] = wl
			end
			i = i + 1

		-- Ordered list item: 1. ...
		elseif line:match("^%s*%d+[%.%)]%s+") then
			local indent, num, body = line:match("^(%s*)(%d+[%.%)])%s+(.*)$")
			local pad = string.rep(" ", #indent)
			local pfx = {
				{ text = pad, style = ST.plain },
				{ text = num .. " ", style = ST.bullet },
			}
			local cont = { { text = pad .. string.rep(" ", #num + 1), style = ST.plain } }
			local wrapped = wrap_segments(parse_inline(body, ST.plain), width, pfx, cont)
			for _, wl in ipairs(wrapped) do
				out[#out + 1] = wl
			end
			i = i + 1

		-- Normal paragraph line
		else
			local wrapped = wrap_segments(parse_inline(line, ST.plain), width, {}, {})
			for _, wl in ipairs(wrapped) do
				out[#out + 1] = wl
			end
			i = i + 1
		end
	end

	if in_code then
		out[#out + 1] = ui.Line(ui.Span("╰" .. string.rep("─", math.max(4, width - 2))):style(ST.code_frame))
	end

	return out
end

function M:peek(job)
	local path = tostring(job.file.path)
	local f, err = io.open(path, "r")
	if not f then
		return ya.preview_widget(job, ui.Text(err or "Cannot read markdown file"):area(job.area):wrap(ui.Wrap.YES))
	end
	local content = f:read(MAX_BYTES) or ""
	f:close()

	local lines = render_markdown(content, job.area.w)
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
	ya.preview_widget(job, ui.Text(shown):area(job.area))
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
