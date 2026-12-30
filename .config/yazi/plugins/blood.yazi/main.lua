--- @since 26.9.1
-- Native zero-dependency, theme-aware Blood (0.0.26) syntax highlighter for Yazi.

local M = {}

local MAX_BYTES = 512 * 1024

local ST = {
	kw = ui.Style():fg("magenta"):bold(),
	ctrl = ui.Style():fg("magenta"),
	decl = ui.Style():fg("blue"):bold(),
	ty = ui.Style():fg("yellow"),
	variant = ui.Style():fg("cyan"),
	fn_name = ui.Style():fg("blue"),
	const_id = ui.Style():fg("red"),
	attr = ui.Style():fg("magenta"):bold(),
	str = ui.Style():fg("green"),
	esc = ui.Style():fg("cyan"),
	num = ui.Style():fg("yellow"),
	comment = ui.Style():fg("darkgray"):italic(),
	doc = ui.Style():fg("cyan"):dim():italic(),
	doc_code = ui.Style():fg("yellow"):dim(),
	op = ui.Style():fg("cyan"),
	plain = ui.Style(),
}

local DECL_KW = {
	namespace = true, pub = true, priv = true, fn = true, struct = true,
	enum = true, trait = true, impl = true, service = true, shareable = true,
	extern = true, const = true, type = true, let = true, mut = true,
	move = true, view = true, test = true,
}

local CTRL_KW = {
	if_ = false,
	["if"] = true, ["else"] = true, match = true, ["while"] = true, loop = true,
	["for"] = true, ["in"] = true, ["return"] = true, ["break"] = true, continue = true,
	try = true, catch = true, fail = true, defer = true, assert = true,
	is = true, as = true, needs = true, fails = true, provide = true,
	from = true, where = true,
}

local PRIM_TY = {
	bool = true, str = true, char = true,
	i8 = true, i16 = true, i32 = true, i64 = true, isize = true,
	u8 = true, u16 = true, u32 = true, u64 = true, usize = true,
	f32 = true, f64 = true,
	Self = true, Option = true, Result = true, Vec = true, Map = true, Set = true,
}

local LIT_KW = {
	["true"] = true, ["false"] = true,
}

local function is_ident_start(b)
	return (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or b == 95
end

local function is_ident_cont(b)
	return is_ident_start(b) or (b >= 48 and b <= 57)
end

local function is_digit(b)
	return b >= 48 and b <= 57
end

local function is_hex(b)
	return is_digit(b) or (b >= 65 and b <= 70) or (b >= 97 and b <= 102)
end

local function is_all_caps(word)
	if #word < 2 then
		return false
	end
	local has_alpha = false
	for i = 1, #word do
		local b = word:byte(i)
		if b >= 97 and b <= 122 then
			return false
		end
		if b >= 65 and b <= 90 then
			has_alpha = true
		end
	end
	return has_alpha
end

local function push_span(spans, text, style)
	if #text == 0 then
		return
	end
	spans[#spans + 1] = ui.Span(text):style(style)
end

local function render_doc_comment(text, spans)
	local i = 1
	local n = #text
	while i <= n do
		local bt = text:find("`", i, true)
		if not bt then
			push_span(spans, text:sub(i), ST.doc)
			break
		end
		if bt > i then
			push_span(spans, text:sub(i, bt - 1), ST.doc)
		end
		local bt2 = text:find("`", bt + 1, true)
		if not bt2 then
			push_span(spans, text:sub(bt), ST.doc)
			break
		end
		push_span(spans, text:sub(bt, bt2), ST.doc_code)
		i = bt2 + 1
	end
end

-- Highlights a string body segment, tinting \escapes and ${...} interpolations.
local function render_string_chunk(chunk, spans)
	local i = 1
	local n = #chunk
	local seg_start = 1
	while i <= n do
		local ch = chunk:sub(i, i)
		if ch == "\\" and i < n then
			if i > seg_start then
				push_span(spans, chunk:sub(seg_start, i - 1), ST.str)
			end
			if chunk:sub(i + 1, i + 1) == "u" and chunk:sub(i + 2, i + 2) == "{" then
				local close = chunk:find("}", i + 3, true)
				if close then
					push_span(spans, chunk:sub(i, close), ST.esc)
					i = close + 1
					seg_start = i
				else
					push_span(spans, chunk:sub(i, i + 1), ST.esc)
					i = i + 2
					seg_start = i
				end
			else
				push_span(spans, chunk:sub(i, i + 1), ST.esc)
				i = i + 2
				seg_start = i
			end
		elseif ch == "$" and chunk:sub(i + 1, i + 1) == "{" then
			local close = chunk:find("}", i + 2, true)
			if close then
				if i > seg_start then
					push_span(spans, chunk:sub(seg_start, i - 1), ST.str)
				end
				push_span(spans, "${", ST.op)
				push_span(spans, chunk:sub(i + 2, close - 1), ST.plain)
				push_span(spans, "}", ST.op)
				i = close + 1
				seg_start = i
			else
				i = i + 1
			end
		else
			i = i + 1
		end
	end
	if seg_start <= n then
		push_span(spans, chunk:sub(seg_start), ST.str)
	end
end

local function highlight_line(raw_line, state, emit)
	local line = raw_line:gsub("\t", "    ")
	local spans = emit and {} or nil
	local i = 1
	local n = #line
	local expect_fn = false

	while i <= n do
		-- Inside multiline block comment /* ... */
		if state.block_comment > 0 then
			local s = i
			while i <= n and state.block_comment > 0 do
				if line:sub(i, i + 1) == "/*" then
					state.block_comment = state.block_comment + 1
					i = i + 2
				elseif line:sub(i, i + 1) == "*/" then
					state.block_comment = state.block_comment - 1
					i = i + 2
				else
					i = i + 1
				end
			end
			if emit then
				push_span(spans, line:sub(s, i - 1), ST.comment)
			end

		-- Inside multiline triple-quoted string """ ... """
		elseif state.triple_str then
			local close = line:find('"""', i, true)
			if close then
				if emit then
					render_string_chunk(line:sub(i, close + 2), spans)
				end
				state.triple_str = false
				i = close + 3
			else
				if emit then
					render_string_chunk(line:sub(i), spans)
				end
				i = n + 1
			end

		else
			local b = line:byte(i)
			local two = line:sub(i, i + 1)

			-- Whitespace
			if b == 32 or b == 13 then
				local s = i
				while i <= n and (line:byte(i) == 32 or line:byte(i) == 13) do
					i = i + 1
				end
				if emit then
					push_span(spans, line:sub(s, i - 1), ST.plain)
				end

			-- Line / doc comment
			elseif two == "//" then
				if emit then
					if line:sub(i, i + 2) == "///" then
						render_doc_comment(line:sub(i), spans)
					else
						push_span(spans, line:sub(i), ST.comment)
					end
				end
				i = n + 1

			-- Block comment open
			elseif two == "/*" then
				state.block_comment = state.block_comment + 1
				local s = i
				i = i + 2
				while i <= n and state.block_comment > 0 do
					if line:sub(i, i + 1) == "/*" then
						state.block_comment = state.block_comment + 1
						i = i + 2
					elseif line:sub(i, i + 1) == "*/" then
						state.block_comment = state.block_comment - 1
						i = i + 2
					else
						i = i + 1
					end
				end
				if emit then
					push_span(spans, line:sub(s, i - 1), ST.comment)
				end

			-- Triple-quoted string
			elseif line:sub(i, i + 2) == '"""' then
				local close = line:find('"""', i + 3, true)
				if close then
					if emit then
						render_string_chunk(line:sub(i, close + 2), spans)
					end
					i = close + 3
				else
					if emit then
						render_string_chunk(line:sub(i), spans)
					end
					state.triple_str = true
					i = n + 1
				end

			-- Double-quoted string
			elseif b == 34 then
				local s = i
				i = i + 1
				while i <= n do
					local c = line:byte(i)
					if c == 92 then
						i = i + 2
					elseif c == 34 then
						i = i + 1
						break
					else
						i = i + 1
					end
				end
				if emit then
					render_string_chunk(line:sub(s, i - 1), spans)
				end

			-- Char literal 'x' or '\n'
			elseif b == 39 then
				local s = i
				i = i + 1
				if i <= n and line:byte(i) == 92 then
					i = i + 2
				elseif i <= n then
					i = i + 1
				end
				if i <= n and line:byte(i) == 39 then
					i = i + 1
				end
				if emit then
					push_span(spans, line:sub(s, i - 1), ST.str)
				end

			-- Attribute @derive / @budget / @export
			elseif b == 64 and i < n and is_ident_start(line:byte(i + 1)) then
				local s = i
				i = i + 1
				while i <= n and is_ident_cont(line:byte(i)) do
					i = i + 1
				end
				if emit then
					push_span(spans, line:sub(s, i - 1), ST.attr)
				end

			-- Dot-prefixed enum shorthand (.Some, .None, .Ok, .Err, .Variant)
			elseif b == 46 and i < n and line:byte(i + 1) >= 65 and line:byte(i + 1) <= 90 then
				local prev_b = i > 1 and line:byte(i - 1) or 0
				if not is_ident_cont(prev_b) and prev_b ~= 41 and prev_b ~= 93 then
					local s = i
					i = i + 1
					while i <= n and is_ident_cont(line:byte(i)) do
						i = i + 1
					end
					if emit then
						push_span(spans, line:sub(s, i - 1), ST.variant)
					end
				else
					if emit then
						push_span(spans, ".", ST.plain)
					end
					i = i + 1
				end

			-- Number literal (hex, binary, float, typed suffix like u64 / i32 / f32)
			elseif is_digit(b) then
				local s = i
				if b == 48 and (line:sub(i + 1, i + 1) == "x" or line:sub(i + 1, i + 1) == "X") then
					i = i + 2
					while i <= n and (is_hex(line:byte(i)) or line:byte(i) == 95) do
						i = i + 1
					end
				elseif b == 48 and (line:sub(i + 1, i + 1) == "b" or line:sub(i + 1, i + 1) == "B") then
					i = i + 2
					while i <= n and (line:byte(i) == 48 or line:byte(i) == 49 or line:byte(i) == 95) do
						i = i + 1
					end
				else
					while i <= n and (is_digit(line:byte(i)) or line:byte(i) == 95) do
						i = i + 1
					end
					if i < n and line:byte(i) == 46 and is_digit(line:byte(i + 1)) then
						i = i + 1
						while i <= n and (is_digit(line:byte(i)) or line:byte(i) == 95) do
							i = i + 1
						end
					end
					if i <= n and (line:byte(i) == 101 or line:byte(i) == 69) then
						local next_b = i < n and line:byte(i + 1) or 0
						if is_digit(next_b) or next_b == 43 or next_b == 45 then
							i = i + 1
							if i <= n and (line:byte(i) == 43 or line:byte(i) == 45) then
								i = i + 1
							end
							while i <= n and (is_digit(line:byte(i)) or line:byte(i) == 95) do
								i = i + 1
							end
						end
					end
				end
				-- Optional numeric type suffix (u8, u16, u32, u64, i8, i16, i32, i64, f32, f64)
				if i <= n and (line:byte(i) == 117 or line:byte(i) == 105 or line:byte(i) == 102) then
					local suf_e = i + 1
					while suf_e <= n and is_digit(line:byte(suf_e)) do
						suf_e = suf_e + 1
					end
					if suf_e > i + 1 then
						i = suf_e
					end
				end
				if emit then
					push_span(spans, line:sub(s, i - 1), ST.num)
				end

			-- Identifier / keyword / type / function call
			elseif is_ident_start(b) then
				local s = i
				while i <= n and is_ident_cont(line:byte(i)) do
					i = i + 1
				end
				local word = line:sub(s, i - 1)
				if emit then
					local next_ch = i <= n and line:sub(i, i) or ""
					if DECL_KW[word] then
						push_span(spans, word, ST.decl)
						if word == "fn" then
							expect_fn = true
						end
					elseif CTRL_KW[word] then
						push_span(spans, word, ST.ctrl)
					elseif LIT_KW[word] then
						push_span(spans, word, ST.num)
					elseif PRIM_TY[word] then
						push_span(spans, word, ST.ty)
					elseif expect_fn then
						push_span(spans, word, ST.fn_name)
						expect_fn = false
					elseif is_all_caps(word) then
						push_span(spans, word, ST.const_id)
					elseif word:byte(1) >= 65 and word:byte(1) <= 90 then
						push_span(spans, word, ST.ty)
					elseif next_ch == "(" then
						push_span(spans, word, ST.fn_name)
					else
						push_span(spans, word, ST.plain)
					end
				end

			-- Multi-char operators
			elseif two == "->" or two == "=>" or two == "??" or two == "==" or two == "!="
				or two == "<=" or two == ">=" or two == "&&" or two == "||" or two == ".."
			then
				local step = (two == ".." and line:sub(i + 2, i + 2) == "=") and 3 or 2
				if emit then
					push_span(spans, line:sub(i, i + step - 1), ST.op)
				end
				i = i + step

			else
				if emit then
					local st = (b == 63 or b == 33) and ST.op or ST.plain
					push_span(spans, line:sub(i, i), st)
				end
				i = i + 1
			end
		end
	end

	return emit and ui.Line(spans) or nil
end

function M:peek(job)
	local path = tostring(job.file.path)
	local f, err = io.open(path, "r")
	if not f then
		return ya.preview_widget(job, ui.Text(err or "Cannot read Blood file"):area(job.area):wrap(ui.Wrap.YES))
	end
	local content = f:read(MAX_BYTES) or ""
	f:close()

	local raw_lines = {}
	for line in (content .. "\n"):gmatch("([^\r\n]*)\r?\n") do
		raw_lines[#raw_lines + 1] = line
	end
	if #raw_lines > 0 and raw_lines[#raw_lines] == "" then
		raw_lines[#raw_lines] = nil
	end

	local skip = job.skip or 0
	if skip > 0 and skip >= #raw_lines then
		return ya.emit("peek", {
			math.max(0, #raw_lines - job.area.h),
			only_if = job.file.url,
			upper_bound = true,
		})
	end

	local first = skip + 1
	local last = math.min(#raw_lines, skip + job.area.h)
	local state = { block_comment = 0, triple_str = false }
	local shown = {}

	for idx = 1, last do
		if idx < first then
			highlight_line(raw_lines[idx], state, false)
		else
			shown[#shown + 1] = highlight_line(raw_lines[idx], state, true)
		end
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
