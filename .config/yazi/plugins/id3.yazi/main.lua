--- @since 26.9.1

local M = {}

local PREFERRED = {
	{ "title", "Title" },
	{ "artist", "Artist" },
	{ "album", "Album" },
	{ "album_artist", "Album artist" },
	{ "albumartist", "Album artist" },
	{ "track", "Track" },
	{ "disc", "Disc" },
	{ "date", "Date" },
	{ "year", "Year" },
	{ "genre", "Genre" },
	{ "publisher", "Publisher" },
	{ "composer", "Composer" },
	{ "comment", "Comment" },
}

local SKIP = {
	encoder = true,
	tlen = true,
	major_brand = true,
	minor_version = true,
	compatible_brands = true,
}

local function merge_tags(dst, src)
	if type(src) ~= "table" then
		return
	end
	for key, value in pairs(src) do
		if type(value) == "string" and value ~= "" then
			dst[key:lower()] = value
		end
	end
end

local function comment_value(tags)
	if tags.comment then
		return tags.comment
	end
	for key, value in pairs(tags) do
		if key:sub(1, 8) == "comment-" then
			return value
		end
	end
end

local function duration_text(seconds)
	seconds = tonumber(seconds)
	if not seconds then
		return nil
	end
	seconds = math.floor(seconds + 0.5)
	local hours = math.floor(seconds / 3600)
	local minutes = math.floor((seconds % 3600) / 60)
	local secs = seconds % 60
	if hours > 0 then
		return string.format("%d:%02d:%02d", hours, minutes, secs)
	end
	return string.format("%d:%02d", minutes, secs)
end

local function bitrate_text(bits)
	bits = tonumber(bits)
	if not bits or bits <= 0 then
		return nil
	end
	return string.format("%d kbps", math.floor(bits / 1000 + 0.5))
end

local function add_line(lines, label, value)
	if value and value ~= "" then
		lines[#lines + 1] = string.format("%-13s %s", label, value)
	end
end

function M.probe(path)
	local output, err = Command("ffprobe")
		:arg({
			"-v",
			"quiet",
			"-show_entries",
			"format=duration,bit_rate,format_name:format_tags:stream=codec_type,codec_name,sample_rate,channels,channel_layout,bit_rate:stream_tags",
			"-of",
			"json",
			path,
		})
		:output()

	if not output then
		return nil, string.format("Failed to start `ffprobe`, error: %s", err)
	elseif not output.status.success then
		return nil, string.format("`ffprobe` exited with error code %s", output.status.code)
	end

	local meta = ya.json_decode(output.stdout)
	if type(meta) ~= "table" then
		return nil, "Failed to decode `ffprobe` output"
	end
	return meta
end

function M.lines(path)
	local meta, err = M.probe(path)
	if not meta then
		return nil, err
	end

	local tags = {}
	local audio
	for _, stream in ipairs(meta.streams or {}) do
		if stream.codec_type == "audio" and not audio then
			audio = stream
			merge_tags(tags, stream.tags)
		end
	end
	merge_tags(tags, meta.format and meta.format.tags)

	local lines = { "----- ID3 Tags -----", "" }
	local seen = {}
	local shown = 0

	for _, item in ipairs(PREFERRED) do
		local key, label = item[1], item[2]
		local value = key == "comment" and comment_value(tags) or tags[key]
		if value and not seen[label] then
			add_line(lines, label, value)
			seen[label] = true
			seen[key] = true
			shown = shown + 1
		end
	end

	local extras = {}
	for key, value in pairs(tags) do
		if not seen[key] and not SKIP[key] and key:sub(1, 8) ~= "comment-" then
			extras[#extras + 1] = { key, value }
		end
	end
	table.sort(extras, function(a, b)
		return a[1] < b[1]
	end)
	for _, item in ipairs(extras) do
		add_line(lines, item[1], item[2])
		shown = shown + 1
	end

	if shown == 0 then
		lines[#lines + 1] = "No ID3 tags"
	end

	lines[#lines + 1] = ""
	lines[#lines + 1] = "----- Audio -----"
	lines[#lines + 1] = ""

	local format = meta.format or {}
	add_line(lines, "Duration", duration_text(format.duration))
	add_line(lines, "Format", format.format_name)
	if audio then
		add_line(lines, "Codec", audio.codec_name)
		add_line(lines, "Bitrate", bitrate_text(audio.bit_rate or format.bit_rate))
		if audio.sample_rate then
			add_line(lines, "Sample rate", audio.sample_rate .. " Hz")
		end
		local channels = audio.channel_layout or (audio.channels and tostring(audio.channels) or nil)
		add_line(lines, "Channels", channels)
	else
		add_line(lines, "Bitrate", bitrate_text(format.bit_rate))
	end

	return lines
end

function M:peek(job)
	local lines, err = M.lines(tostring(job.file.path))
	if not lines then
		return ya.preview_widget(job, ui.Text(err):area(job.area):wrap(ui.Wrap.YES))
	end

	local skip = job.skip or 0
	if skip > 0 and skip >= #lines then
		return ya.emit("peek", {
			math.max(0, #lines - job.area.h),
			only_if = job.file.url,
			upper_bound = true,
		})
	end

	local shown = {}
	for i = skip + 1, math.min(#lines, skip + job.area.h) do
		shown[#shown + 1] = lines[i]
	end
	ya.preview_widget(job, ui.Text(shown):area(job.area):wrap(ui.Wrap.YES))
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
